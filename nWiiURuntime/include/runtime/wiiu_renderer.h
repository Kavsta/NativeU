#pragma once
#include "runtime/window_title.h"
#include "runtime/dynres.h"
#include "runtime/feat_registry.h"
#include "runtime/nxpak.h"
#include "runtime/thread_cpu.h"
#include "runtime/key_less.h"
#include "runtime/render_bound.h"
#include "runtime/disk_memo.h"
#include "runtime/cap_census.h"
#include "runtime/draw_packet.h"
#include "runtime/guest_cores.h"
#include "runtime/thread_role.h"
#include "runtime/render_arena.h"
#include "runtime/alloc_line_hook.h"
#include "runtime/pad_script.h"
#include "runtime/savestate.h"
#include "runtime/window_placement.h"
#include "runtime/audio_out.h"
#include "runtime/audio_pace.h"
#include "runtime/frame_timeline.h"
#include "runtime/dock_icon.h"

#include "runtime/frame_log.h"
#include "runtime/draw_input_extra.h"
#include "runtime/gpu_written.h"
#include "runtime/native_movie.h"
#include "runtime/gpu_time.h"
#include "runtime/env_cache.h"
#include "runtime/hinted_map.h"
#include "runtime/render_diet.h"
#include "runtime/env_parse.h"
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/flightrec.h"
#include "runtime/gx2_bcn.h"
#include "runtime/gx2_clear_fill.h"
#include "runtime/gx2_draw_prep.h"
#include "runtime/gx2_prep_draw.h"
#include "runtime/gx2_prep_index_hash.h"
#include "runtime/gx2_depth_array.h"
#include "runtime/gx2_poly_offset.h"
#include "runtime/gx2_format.h"
#include "runtime/gx2_rgba32f.h"
#include "runtime/mac_play_activity.h"
#include "runtime/latte_tiling.h"
#include "runtime/latte_rgba8.h"
#include "runtime/draw_census.h"
#include "runtime/draw_cull.h"
#include "runtime/frame_cost.h"
#include "runtime/cp_prof.h"
#include "runtime/draw_direct.h"
#include "runtime/render_resolve_profile.h"
#include "runtime/render_resolve.h"
#include "runtime/draw_delta.h"
#include "runtime/draw_delta_tex.h"
#include "runtime/draw_delta_state.h"
#include "runtime/ublock_bind.h"
#include "runtime/nx_alpha_fold.h"
#include "runtime/so_batch.h"
#include "runtime/so_cpu.h"
#include "runtime/so_spirv.h"
#include "runtime/dd_fast.h"
#include "runtime/so_guest.h"
#include "runtime/memory_watch.h"
#include "runtime/uniform_direct.h"
#include "runtime/uniform_range.h"
#include "runtime/draw_memo.h"
#include "runtime/heap_oplog.h"
#include "runtime/host_pc_sample.h"
#include "runtime/latte_surface.h"
#include "runtime/gx2_mrt.h"
#include "runtime/gx2_rt_sample.h"
#include "runtime/gx2_rt_mip.h"
#include "runtime/gx2_blend_constant.h"
#include "runtime/target_dump.h"
#include "runtime/gx2_scan_convert.h"
#include "runtime/scan_async.h"
#include "runtime/gx2_sampler.h"
#include "runtime/gx2_surface_cache.h"
#include "runtime/gx2_surface_copy.h"
#include "runtime/gx2_surface_readback.h"
#include "runtime/gx2_runtime.h"
#include "runtime/special_state.h"
#include "runtime/gx2_texture_extent.h"
#include "runtime/gx2_uniform_read.h"
#include "runtime/gx2_texture_signature.h"
#include "runtime/tex_preload.h"
#include "runtime/boot_image_title.h"
#include "runtime/compile_card.h"
#include "runtime/load_overlay.h"
#include "runtime/present_hold.h"
#include "runtime/frame_spike.h"
#include "runtime/load_block.h"
#include "runtime/inline_why.h"
#include "runtime/translate_dedupe.h"
#include "runtime/res_scale.h"
#include "runtime/rt_scale.h"
#include "runtime/metalfx_upscale.h"
#include "runtime/latte_shader.h"
#include "runtime/sdl_gamepad_display.h"
#include "runtime/sdl_input_controls.h"
#include "runtime/sdl_present_geometry.h"
#include "runtime/sdl_scan_upload.h"
#include "runtime/sdl_event_pump.h"
#include "runtime/gx2_stream_pool.h"
#include "runtime/shader_async.h"
#include "runtime/shader_cache.h"
#include "runtime/spirv_lease.h"
#include "runtime/tex_budget.h"
#include "runtime/mem_budget.h"
#include "runtime/first_launch.h"
#include "runtime/pretranslate.h"
#include "runtime/title_config.h"
#include "runtime/gx2_raster_state.h"
#include "runtime/wiiu_gpu.h"
#include "runtime/async_render.h"
#include "runtime/snap_span.h"
#include "runtime/render_thread.h"
#include "runtime/snap_plan.h"
#include "runtime/snap_targets.h"
#if defined(NWIIU_PLATFORM_SWITCH)
#include "nx/live_read.h"  // nxlive NWIIU_NX_LIVE_READ
#endif
#include "runtime/live_words.h"  // nxlive49 LIVE words (render domain, applied at swap; inert off the Switch)

#include <thread>
#include <exception>
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#if defined(__APPLE__)
#include <mach/mach_time.h>
#endif
#include "runtime/nx_count.h"
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <bit>
#include <cmath>
#include <limits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#ifdef NWIIU_EDGE_TOKEN
#include "runtime/native_edges.h"
#endif
#ifdef NWIIU_PGO_GEN
extern "C" int __llvm_profile_write_file(void);
#endif

namespace nwii::runtime {

class WiiURenderer {
public:
    // best5: guest (GX2) swaps so far; runtime cards (prewarm/boot) are not counted. Any thread.
    uint64_t guest_swaps() const { return guest_swaps_pub_.load(std::memory_order_relaxed); }

    WiiURenderer(ExecutionImage& image, CafeRuntime& cafe)
        : image_(image), cafe_(cafe), gx2_(cafe.gx2()), gamepad_display_(cafe) {
        diet_setup();  // nxrdiet
#if defined(__APPLE__) && !defined(NWIIU_PLATFORM_SWITCH)
        membudget::start_host_governor();  // nxmembudget NWIIU_MEMBUDGET (off by default; no-op then)
#endif
        SDL_WindowFlags launch_flags = SDL_WINDOW_RESIZABLE;
#if defined(__APPLE__)
        const auto* desktop_setting = NWII_CACHED_GETENV("NWIIU_DESKTOP_ONLY");
        const bool desktop = desktop_setting && std::string_view(desktop_setting) == "1";
        if (desktop) {
            SDL_SetHintWithPriority(SDL_HINT_MAC_BACKGROUND_APP, "1", SDL_HINT_OVERRIDE);
            SDL_SetHintWithPriority(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0", SDL_HINT_OVERRIDE);
            SDL_SetHintWithPriority(SDL_HINT_WINDOW_ACTIVATE_WHEN_RAISED, "0", SDL_HINT_OVERRIDE);
            launch_flags |= SDL_WINDOW_HIDDEN;
        }
#endif
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
            fail("SDL_Init");
        }
        nwii_set_dock_icon_from_env();
        window_ = SDL_CreateWindow(wintitle::base(NWII_CACHED_GETENV("NWIIU_WINDOW_TITLE")).c_str(), 1280, 720,
                                   launch_flags |
                                       // pm-mfx2 NWIIU_WINDOW_HIDPI (default on): real
                                       // pixels on Retina for the card and the present
                                       (cardtext::hidpi_window(NWII_CACHED_GETENV("NWIIU_WINDOW_HIDPI"))
                                            ? SDL_WINDOW_HIGH_PIXEL_DENSITY
                                            : 0));
        if (window_ == nullptr) {
            SDL_Quit();
            fail("SDL_CreateWindow");
        }
#if defined(__APPLE__)
        if (desktop && !MacPlayActivity::show_on_desktop(SDL_GetPointerProperty(
                SDL_GetWindowProperties(window_), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr))) {
            SDL_DestroyWindow(window_);
            SDL_Quit();
            throw std::runtime_error("Desktop-only presentation unavailable");
        }
#endif
        // NWIIU_WINDOW_SCREEN/PERCENT/FULLSCREEN/TOP (window_placement.h).
        window_placement::apply_from_env(window_, 1280, 720);
        play_activity_.begin();
        const char* renderer_driver = NWII_CACHED_GETENV("NWIIU_RENDER_DRIVER");
        if (renderer_driver == nullptr) {
#if defined(__APPLE__)
            renderer_driver = "metal";
#else
            renderer_driver = "vulkan";
#endif
        }
        // SDL 3.4 can render on the same queue as the Wii U GPU. A specific
        // renderer override still wins. The control uses the same backend and
        // ordinary synchronous RGBA uploads, for a matched colour comparison.
#if SDL_VERSION_ATLEAST(3, 4, 0)
        const char* direct = NWII_CACHED_GETENV("NWIIU_SCAN_DIRECT");
        if (direct && (std::string_view(direct) == "1" || std::string_view(direct) == "control") &&
            !NWII_CACHED_GETENV("NWIIU_RENDER_DRIVER")) {
            gpu_ = std::make_unique<WiiUGpu>();
            renderer_ = SDL_CreateGPURenderer(gpu_->device(), window_);
            if (renderer_ && SDL_GetGPURendererDevice(renderer_) != gpu_->device()) {
                SDL_DestroyRenderer(renderer_);
                renderer_ = nullptr;
            }
            if (renderer_) {
                shared_renderer_ = true;
                if (!SDL_GetRenderOutputSize(renderer_, &gpu_window_size_.width,
                                             &gpu_window_size_.height)) {
                    fail("SDL GPU window size");
                }
                scan_direct_ = direct[0] == '1';
                std::fprintf(stderr, "SCAN-DIRECT shared device, copies=%s\n",
                             scan_direct_ ? "gpu" : "control");
            } else {
                std::fprintf(stderr, "SCAN-DIRECT renderer unavailable: %s\n", SDL_GetError());
            }
        }
#endif
        if (!renderer_) renderer_ = SDL_CreateRenderer(window_, renderer_driver);
        if (renderer_ == nullptr) {
            gpu_.reset();
            SDL_DestroyWindow(window_);
            window_ = nullptr;
            SDL_Quit();
            fail("SDL Vulkan renderer");
        }
        SDL_AudioSpec audio_spec{};
        audio_spec.format = SDL_AUDIO_S16;
        audio_spec.channels = 2;
        audio_spec.freq = 48000;
        audio_ = SDL_OpenAudioDeviceStream(
            SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &audio_spec, nullptr, nullptr);
        // SDL opens the device paused. Accumulate actual AX samples before
        // starting playback so a slow presentation cannot immediately starve it.
        audio_priming_ = audio_buffer_ms_ != 0;
        if (audio_ == nullptr || (!audio_priming_ && !SDL_ResumeAudioStreamDevice(audio_))) {
            SDL_DestroyAudioStream(audio_);
            audio_ = nullptr;
            SDL_DestroyRenderer(renderer_);
            renderer_ = nullptr;
            gpu_.reset();
            SDL_DestroyWindow(window_);
            window_ = nullptr;
            SDL_Quit();
            fail("SDL audio");
        }
        // wp12: device-side underrun accounting + the optional jitter cushion
        // (NWIIU_AUDIO_STATS / NWIIU_AUDIO_CUSHION_MS; both off = no callback).
        audio_stats_ = NWII_CACHED_GETENV("NWIIU_AUDIO_STATS") != nullptr;
        if (audio_stats_ || audio_meter_.cushion_bytes() != 0) {
            SDL_SetAudioStreamGetCallback(
                audio_,
                [](void* meter, SDL_AudioStream*, int additional, int total) {
                    static_cast<audioout::Meter*>(meter)->on_pull(additional, total);
                },
                &audio_meter_);
        }
        {
            // nxbest3 NWIIU_AX_SILENT=1: AX voices advance, nothing is mixed (see CafeRuntime::set_audio_silent).
            // On the Switch NWIIU_MUTE=1 implies it (NWIIU_AX_SILENT=0 overrides); elsewhere only the explicit word.
#if defined(NWIIU_PLATFORM_SWITCH)
            const char* mute_word = NWII_CACHED_GETENV("NWIIU_MUTE");
#else
            const char* mute_word = nullptr;
#endif
            const bool silent = CafeRuntime::audio_silent_from_env(NWII_CACHED_GETENV("NWIIU_AX_SILENT"), mute_word);
            cafe_.set_audio_silent(silent);
            if (silent) std::fprintf(stderr, "AX-SILENT on: voices advance, no mix/aux/final-mix/capture\n");
        }
        {   // nxaudio4 NWIIU_AUDIO_DIRECT=1 (with DEVICE_CLOCK=1): AX service points between swaps (audio_pace.h, Direct)
            const audiopace::Config pace = audiopace::parse(NWII_CACHED_GETENV("NWIIU_AUDIO_DEVICE_CLOCK"), nullptr, nullptr);
            audio_direct_cfg_ = audiopace::parse_direct(
                NWII_CACHED_GETENV("NWIIU_AUDIO_DIRECT"), NWII_CACHED_GETENV("NWIIU_AUDIO_DIRECT_PERIOD_MS"),
                NWII_CACHED_GETENV("NWIIU_AUDIO_DIRECT_CAP"), NWII_CACHED_GETENV("NWIIU_AUDIO_DIRECT_FLOOR_MS"),
                NWII_CACHED_GETENV("NWIIU_AUDIO_DIRECT_LOAD_MS"));
            {   // nxaudio5: with the pump's transition fade / stall loop a load-length gap is a transition, not a
                // reason to hold ~800 ms of latency: gaps count at most 250 ms unless NWIIU_AUDIO_DIRECT_GAP_CAP_MS says
                const char* gc = NWII_CACHED_GETENV("NWIIU_AUDIO_DIRECT_GAP_CAP_MS");
                const char* tf = NWII_CACHED_GETENV("NWIIU_AUDIO_TRANSITION_FADE");
                const char* sl = NWII_CACHED_GETENV("NWIIU_AUDIO_STALL_LOOP");
                const bool trans = (tf != nullptr && tf[0] == '1') || (sl != nullptr && sl[0] == '1');
                audiopace::parse_direct_gap_cap(audio_direct_cfg_, gc != nullptr ? gc : trans ? "250" : nullptr);
            }
            audio_direct_ = audio_direct_cfg_.on && pace.on && !cafe_.audio_silent() && audio_ != nullptr;
            if (audio_direct_) {
                cafe_.set_audio_point([](void* self, uint64_t now) {
                    static_cast<WiiURenderer*>(self)->service_audio_direct(now);
                }, this, audio_direct_cfg_.period_ns);
                const char* slow = NWII_CACHED_GETENV("NWIIU_AUDIO_DIRECT_SLOW");
                std::fprintf(stderr, "nxaudio4: AUDIO-DIRECT on period_ms=%llu cap=%u floor_ms=%u load_ms=%u gap_cap_ms=%llu"
                             " point=cafe0-worker+swap guard=owed<cap slow=%s\n",
                             static_cast<unsigned long long>(audio_direct_cfg_.period_ns / 1'000'000ull),
                             audio_direct_cfg_.cap_frames, audio_direct_cfg_.floor_samples / 48,
                             audio_direct_cfg_.load_floor_samples / 48,
                             static_cast<unsigned long long>(audio_direct_cfg_.gap_cap_ns / 1'000'000ull),
                             audiopace::parse_guard(slow).slow_on ? "on" : "off");
            } else if (audio_direct_cfg_.on) {  // nxaudiodirect: say why the word did nothing
                std::fprintf(stderr, "nxaudio4: AUDIO-DIRECT requested but off (needs NWIIU_AUDIO_DEVICE_CLOCK=1: %d,"
                             " silent=%d, stream=%d)\n", pace.on ? 1 : 0, cafe_.audio_silent() ? 1 : 0, audio_ != nullptr ? 1 : 0);
            }
        }
        if (!gpu_) gpu_ = std::make_unique<WiiUGpu>();
        const auto initial_layout = NWII_CACHED_GETENV("NWIIU_DRC_PRESENT")
            ? GamePadLayout::corner : GamePadLayout::hidden;
#if defined(__APPLE__)
        if (!desktop) {
            menu_controls_.attach(this, request_menu_control, static_cast<int>(initial_layout),
                                  active_upscale(), !res_cfg_.on() && metalfx::available(),
                                  request_input_control);
        } else {
            std::fprintf(stderr, "DESKTOP-AUDIO driver=%s\n", SDL_GetCurrentAudioDriver());
        }
#endif
        run_startup_prewarm();
        input_controls_.initialize();
        // nu-pad: the gamepad is sampled on its own thread, the guest reads the
        // latest state lock-free (NWIIU_PAD_THREAD=0 = sample on this thread).
        cafe_.set_fast_pad(input_controls_.fast_latch());
        cafe_.set_fast_pad_downs(input_controls_.fast_downs());  // nxinput (NWIIU_PAD_MIN_READS)
        cafe_.set_fast_pad_down_counts(input_controls_.fast_down_counts());  // nxlatch (NWIIU_PAD_LATCH_FRAMES)
        gamepad_display_.initialize(window_, renderer_, initial_layout);
        gx2_.attach_event_callback(this, render_event);
        install_surface_hook();
        // NWIIU_ASYNC_RENDER=1 (default off) records GX2 events into
        // a command ring on the guest thread; this (SDL main) thread renders.
        if (const char* async = NWII_CACHED_GETENV("NWIIU_ASYNC_RENDER");
            async != nullptr && async[0] == '1') {
            async_ = true;
            if (const char* frames = NWII_CACHED_GETENV("NWIIU_ASYNC_FRAMES")) {
                async_frames_ = std::max<uint32_t>(
                    1, static_cast<uint32_t>(std::strtoul(frames, nullptr, 10)));
            }
            gx2_.set_async_render(
                [this](int timeout_us) { async_service(timeout_us); },
                [this] { async_wake(); });
            std::fprintf(stderr,
                         "ASYNC-RENDER on: ring, <= %u frames in flight\n",
                         async_frames_);
        }
        // nxgen (write_gen.h) NWIIU_NX_GEN / NWIIU_NX_GEN_VERIFY (default off):
        // write generations per guest page; unchanged ranges are neither
        // copied (guest side, retained store) nor re-hashed (render side).
        gen_cfg_ = wgen::config_from_env();
        // nxrendergrow NWIIU_NX_RENDER_BOUND=1|verify (default off, render_bound.h).
        if (rbound::mode() != rbound::Mode::Off) {
            stream_cache_.set_dynamic_bound(rbound::kDynamicCap, rbound::mode() == rbound::Mode::Verify);
            std::fprintf(stderr, "nxrbound: mode=%s dyn_cap=%zu stale_cap=%zu sweep_frames=%u\n",
                         rbound::name(rbound::mode()), rbound::kDynamicCap, rbound::kStaleCountCap,
                         rbound::kSweepFrames);
        }
        // nxscanmemo NWIIU_NX_SCAN_MEMO=2 (default off): 2-way index scan memo (write_gen.h).
        if (const char* m = std::getenv("NWIIU_NX_SCAN_MEMO"); m != nullptr && m[0] == '2' && m[1] == '\0') {
            gen_scan_memo_.set_two_way(true);
            std::fprintf(stderr, "nxscanmemo: NWIIU_NX_SCAN_MEMO=2 (4096 sets x 2 ways)%s\n",
                         gen_cfg_.on() ? "" : " - needs NWIIU_NX_GEN, unused");
        }
        if (const char* f = std::getenv("NWIIU_NX_SCAN_MEMO_FAULT"); f != nullptr && std::strcmp(f, "nogen") == 0)
            gen_scan_memo_.ignore_gen_for_test();
        // nxF3a NWIIU_NX_SHADER_BULK=1 (default off): descriptor and fetch
        // program compares on live spans instead of word reads.
        nx_shader_bulk_ = envparse::flag(NWII_CACHED_GETENV("NWIIU_NX_SHADER_BULK"));
        shader_memo_.set_bulk(nx_shader_bulk_, gen_cfg_.verify, &gen_render_);
        if (gen_cfg_.on()) {
            gen_map_ = wgen::activate();
            gen_map_->set_inval_policy(gen_cfg_.inval);  // nxgen2 NWIIU_NX_GEN_INVAL
            if (gen_cfg_.has(wgen::kSpan))
                stream_cache_.set_gen(gen_map_, gen_cfg_.fast, gen_cfg_.verify, &gen_render_);
            gen_tex_on_ = gen_cfg_.has(wgen::kTexture);
            if (wgen::parse_flag(std::getenv("NWIIU_NX_GEN_WHO"))) gen_map_->enable_who();  // nxL1 diag
            if (gen_cfg_.has(wgen::kShader))  // nxL1: only with NWIIU_SHADER_MEMO (resolve is its only caller)
                shader_memo_.set_gen(gen_map_, gen_cfg_.fast, gen_cfg_.verify, &gen_render_);
            char kinds[96] = "";
            for (uint32_t k = wgen::kUblock; k < wgen::kKinds; ++k) {
                if ((gen_cfg_.kinds & (1u << k)) == 0) continue;
                if (kinds[0] != '\0') std::strncat(kinds, ",", sizeof kinds - std::strlen(kinds) - 1);
                std::strncat(kinds, wgen::kKindNames[k], sizeof kinds - std::strlen(kinds) - 1);
            }
            std::fprintf(stderr, "nxgen: on mode=%s kinds=%s inval=%s stats=%s\n",
                         gen_cfg_.fast ? (gen_cfg_.verify ? "fast+verify" : "fast") : "verify", kinds,
                         wgen::kInvalPolicyNames[static_cast<int>(gen_cfg_.inval)],
                         gen_map_->stats_atomic() ? "atomic" : "per-thread");  // nxcapdiet
        }
        // nxdrawpkt NWIIU_NX_DRAW_PACKET=1|verify (default off): per-site inline caches (draw_packet.h).
        if (pkt_mode_ != drawpkt::Mode::off) {
            pkt_table_.configure(envparse::count_at_least(std::getenv("NWIIU_NX_DRAW_PACKET_N"), 16, 4096));
            pkt_table_.set_recycle(rarena_on_);  // nxdrawalloc: swept packets keep their buffers
            std::fprintf(stderr, "drawpkt: mode=%s cap=%zu tex=on pipe=on shader=%s geom=%s\n",
                         drawpkt::mode_name(pkt_mode_), pkt_table_.capacity(),
                         shader_memo_.handle_mode() ? "on"
                                                    : "idle (needs NWIIU_SHADER_MEMO + NX_GEN kind shader + "
                                                      "NX_SHADER_BULK, no NX_GEN_VERIFY)",
                         pkt_geom_mode() ? (prep_draw_mode_ == prepdraw::Mode::Reuse ||
                                                    prep_draw_mode_ == prepdraw::Mode::Verify
                                                ? "on"
                                                : "idle (needs NWIIU_PREP_DRAW=1|verify)")
                                         : "idle (needs NX_GEN kind span, fast, no NX_GEN_VERIFY, VTX_CACHE_FAST)");
            std::fprintf(stderr, "nxtexkey: NWIIU_NX_TEX_BYTEKEY=%s (tex slot keyed on descriptor bytes%s)\n",
                         drawpkt::bytekey_name(pkt_bytekey_),
                         pkt_bytekey_ == drawpkt::ByteKey::off
                             ? ""
                             : depth_fix_on_ ? " + sampled depth" : "; sampled depth idle (needs NWIIU_DEPTH_SAMPLE_FIX)");
            std::fprintf(stderr, "pktstable: site=%s shader=%s\n", (pkt_stable_ & drawpkt::kStableSite) ? "on" : "off",
                         (pkt_stable_ & drawpkt::kStableShader) ? "on" : "off");
        }
        // csrender NWIIU_RENDER_THREAD=1|serial (default off): live-read
        // render thread (render_thread.h). The guest thread queues events
        // without snapshots; this (SDL main) thread reads guest memory when
        // it executes them, ordered by the ticket fences in Gx2Runtime.
        if (const auto mode = rthread::parse_mode(
                NWII_CACHED_GETENV("NWIIU_RENDER_THREAD"));
            mode != rthread::Mode::off) {
            // multicore: the parallel scheduler from NWIIU_GUEST_CORES=2|3 keeps the live render thread (GX2
            // handlers run under the HLE gate, so the ring still has one producer at a time); the legacy
            // NWIIU_HOST_THREADS word keeps its old rule.
            if (async_) {
                std::fprintf(stderr, "RENDER-THREAD ignored: NWIIU_ASYNC_RENDER is set\n");
            } else if (!guestcores::render_thread_allowed() && !rthread::host_compatible(
                           NWII_CACHED_GETENV("NWIIU_HOST_THREADS"), NWII_CACHED_GETENV("NWIIU_PARALLEL_RENDER"),
                           NWII_CACHED_GETENV("NWIIU_RENDER_THREAD_SNAP"))) {
                std::fprintf(stderr, "RENDER-THREAD ignored: use cooperative scheduling or NWIIU_PARALLEL_RENDER=1 with SNAP=2\n");
            } else {
                async_ = true;
                live_ = true;
                live_serial_ = mode == rthread::Mode::serial;
                const char* verify = NWII_CACHED_GETENV("NWIIU_RENDER_THREAD_VERIFY");
                live_verify_ = verify != nullptr && verify[0] == '1';
                // wwhd5: return to the scheduler loop between commands once
                // the guest budget is done (render_thread.h parse_yield).
                live_yield_ = rthread::parse_yield(NWII_CACHED_GETENV("NWIIU_RENDER_THREAD_YIELD"));
                // 256 slots of ~12.6 KB stay inside the L2 cache; a full ring
                // only makes the guest wait for one slot (back pressure).
                live_ring_ = std::make_unique<rthread::Ring<LiveCommand>>(
                    rthread::parse_ring_slots(NWII_CACHED_GETENV("NWIIU_RENDER_THREAD_RING")));
                // nxrender R1b: a full ring wakes the guest at half-empty (default off).
                live_ring_->set_refill(rthread::parse_refill(
                    NWII_CACHED_GETENV("NWIIU_RENDER_THREAD_REFILL"), live_ring_->capacity()));
                if (live_ring_->refill() > 1)
                    std::fprintf(stderr, "RENDER-THREAD ring=%zu refill=%zu\n", live_ring_->capacity(),
                                 live_ring_->refill());
                // nxresolve0: S1 / S2 counters only (render_resolve_profile.h)
                if (resolveprof::parse_profile(std::getenv("NWIIU_NX_RESOLVE_AHEAD"))) {
                    resolve_prof_ = std::make_unique<resolveprof::Profile>();
                    std::fprintf(stderr, "nxresolve: mode=profile (counters only, no helper thread)\n");
                }
                // nxresolve1: =1|verify starts the helper at the first live_service (ra_start: refusals there)
                ra_mode_ = resolve::parse_mode(std::getenv("NWIIU_NX_RESOLVE_AHEAD"));
                ra_pending_ = ra_mode_ != resolve::Mode::off;
                if (const char* v = std::getenv("NWIIU_NX_RESOLVE_S2"); !ra_pending_ && v != nullptr && v[0] != '\0' &&
                                                                        std::strcmp(v, "0") != 0) {
                    std::fprintf(stderr, "nxs2: NWIIU_NX_RESOLVE_S2=%s refused (needs NWIIU_NX_RESOLVE_AHEAD=1|verify), "
                                         "word off\n", v);
                    feat::ignore("NWIIU_NX_RESOLVE_S2", "needs NWIIU_NX_RESOLVE_AHEAD=1|verify");  // featlog
                }
                // nxdelta step 0: delta-draw counters only (draw_delta.h)
                if (const auto dm = drawdelta::parse(std::getenv("NWIIU_NX_DRAW_DELTA")); dm != drawdelta::Mode::off) {
                    delta_prof_ = std::make_unique<drawdelta::Profile>(dm);
                    std::fprintf(stderr, "nxdelta: mode=%s (counters only, state_bytes=%u)\n",
                                 dm == drawdelta::Mode::verify ? "verify" : "profile",
                                 static_cast<unsigned>(sizeof(Gx2State)));
                }
                // nxdelta1: state copy of dirty chunks (draw_delta_state.h); refused with readers of queued slots
                if (const auto sm = dstate::parse(std::getenv("NWIIU_NX_DRAW_DELTA_STATE")); sm != dstate::Mode::off) {
                    const char* why = ra_mode_ != resolve::Mode::off ? "NWIIU_NX_RESOLVE_AHEAD reads queued slots"
                                      : so_hoist_depth_ != 0      ? "NWIIU_SO_HOIST reads queued slots"
                                                                  : nullptr;
                    if (why != nullptr) {
                        std::fprintf(stderr, "nxdelta1: NWIIU_NX_DRAW_DELTA_STATE=%s refused (%s), word off\n",
                                     dstate::mode_name(sm), why);
                        feat::ignore("NWIIU_NX_DRAW_DELTA_STATE", why);  // featlog
                    } else {
                        dstate_mode_ = sm;
                        dstate_fault_ = dstate::parse_fault(std::getenv("NWIIU_NX_DRAW_DELTA_STATE_FAULT"));
                        dstate_enc_ = std::make_unique<dstate::StateEncoder>(dstate::state_plan());
                        dstate_shadow_ = std::make_unique<Gx2State>();
                        std::fprintf(stderr, "nxdelta1: NWIIU_NX_DRAW_DELTA_STATE=%s (state_bytes=%u chunks=%u%s)\n",
                                     dstate::mode_name(sm), static_cast<unsigned>(sizeof(Gx2State)),
                                     static_cast<unsigned>(dstate::StatePlan::kChunks),
                                     dstate_fault_ ? " TEST FAULT dropchunk" : "");
                    }
                }
                gx2_.set_async_render(
                    [this](int timeout_us) { live_service(timeout_us); },
                    [this] { live_ring_->interrupt(); });
                gx2_.set_render_live(
                    [this] { return live_ring_->submitted(); },
                    [this](uint64_t ticket, int kind) { live_wait(ticket, kind); },
                    [this](const Gx2SurfaceOp& op) { return live_surface_request(op); },
                    [this] { return live_ring_->completed(); });
                uint32_t frames = 0;
                if (const char* value = NWII_CACHED_GETENV("NWIIU_RENDER_THREAD_FRAMES"))
                    frames = value[0] == '1' && !live_serial_ ? 1 : 0;
                gx2_.set_render_live_frames(frames);
                // stage 2b: surface requests with a known "handled" answer
                // are queued without a fence (default off).
                const char* surf_async = NWII_CACHED_GETENV("NWIIU_RENDER_THREAD_SURF_ASYNC");
                // 1 = clears only (Cemu: GX2CopySurface / depth convert are
                // finished when the call returns, i.e. a drain the title may
                // rely on); 2 = clears, copies and depth copies.
                live_surf_async_ = live_serial_ ? 0
                                 : rthread::parse_surf_async(surf_async);
                // stage 2c: by-value copies of each queued draw's inputs
                // (default off).
                // stage 2d (=2): only the bytes the shaders read (snap_plan.h).
                live_snap_level_ = rthread::parse_snap(NWII_CACHED_GETENV("NWIIU_RENDER_THREAD_SNAP"));
                if (const char* ff = NWII_CACHED_GETENV("NWIIU_SNAP_FLIP_FULL"))
                    live_snap_flip_full_ = static_cast<uint32_t>(std::strtoul(ff, nullptr, 10));
                // level 2 is only correct with by-value draw inputs
                if (const uint32_t level = rthread::effective_surf_async(
                        live_surf_async_, live_snap_level_, live_serial_);
                    level != live_surf_async_) {
                    std::fprintf(stderr, "RENDER-THREAD surf_async=2 needs "
                                         "NWIIU_RENDER_THREAD_SNAP=1|2: using 1 (clears only)\n");
                    live_surf_async_ = level;
                }
                if (live_snap_level_ != 0) {
                    snap_clock_off_ = envparse::flag(NWII_CACHED_GETENV("NWIIU_SNAP_SKIP_TIMER"));
                    snap_batch_ranges_ = envparse::flag(NWII_CACHED_GETENV("NWIIU_SNAP_BATCH_RANGES"));
#if defined(__APPLE__)
                    live_snap_ticks_ = envparse::flag(NWII_CACHED_GETENV("NWIIU_SNAP_RAW_TICKS")) &&
                                       mach_timebase_info(&snap_timebase_) == KERN_SUCCESS &&
                                       snap_timebase_.denom != 0;
#endif
                    const size_t mb = rthread::parse_size(
                        NWII_CACHED_GETENV("NWIIU_RENDER_THREAD_SNAP_MB"), 64, 4, 1024);
                    live_snap_vtx_max_ = static_cast<uint32_t>(
                        rthread::parse_size(NWII_CACHED_GETENV("NWIIU_RENDER_THREAD_SNAP_VTX_KB"),
                                            1024, 1, 65536) << 10);
                    // stage 2e (NWIIU_RENDER_THREAD_SNAP_DESC=1): descriptors
                    // shared by content-checked slots after the arena
                    const char* desc = NWII_CACHED_GETENV("NWIIU_RENDER_THREAD_SNAP_DESC");
                    const bool desc_on = desc != nullptr && desc[0] == '1' && desc[1] == 0;
                    const char* dedup = NWII_CACHED_GETENV("NWIIU_SNAP_UNIQUE_TEXTURES");
                    unique_textures_ = !desc_on && dedup && std::string_view(dedup) == "1";
                    constexpr uint32_t kDescSlots = 16384;
                    // nxgen (write_gen.h): retained copies after the descriptor slots
                    const size_t desc_bytes = desc_on ? rthread::DescCache::storage_bytes(kDescSlots) : 0;
                    const bool gen_store_on = gen_cfg_.on() &&
                        (gen_cfg_.kinds & (wgen::bit(wgen::kUblock) | wgen::bit(wgen::kIndex) |
                                           wgen::bit(wgen::kVertex))) != 0;
                    const size_t gen_bytes = gen_store_on ? size_t{gen_cfg_.store_mb} << 20 : 0;
                    // NWIIU_NX_SNAP_TARGETS=1|verify (snap_targets.h): own slots after the retained copies
                    const char* targets = std::getenv("NWIIU_NX_SNAP_TARGETS");
                    const int targets_mode = targets == nullptr ? 0 : std::string_view(targets) == "1" ? 1
                                             : std::string_view(targets) == "verify" ? 2 : 0;
                    const size_t target_bytes =
                        targets_mode ? rthread::DescCache::storage_bytes(SnapTargets::kSlots) : 0;
                    size_t arena_mb = mb;
                    if (gen_store_on && gen_cfg_.fast &&
                        NWII_CACHED_GETENV("NWIIU_RENDER_THREAD_SNAP_MB") == nullptr)
                        arena_mb = std::max<size_t>(16, mb > gen_cfg_.store_mb ? mb - gen_cfg_.store_mb : 16);
                    live_snap_ = std::make_unique<rthread::SnapArena>(arena_mb << 20, desc_bytes + gen_bytes + target_bytes);
                    if (targets_mode) {
                        snap_targets_ = std::make_unique<SnapTargets>(
                            live_snap_->extra() + desc_bytes + gen_bytes,
                            live_snap_->extra_offset() + desc_bytes + gen_bytes);
                        snap_targets_verify_ = targets_mode == 2;
                        std::fprintf(stderr, "snap-targets: mode=%s\n", targets_mode == 2 ? "verify" : "1");
                    }
                    if (desc_on)
                        live_desc_ = std::make_unique<rthread::DescCache>(
                            live_snap_->extra(), live_snap_->extra_offset(), kDescSlots);
                    if (gen_store_on) {
                        gen_store_ = std::make_unique<wgen::Store>(
                            live_snap_->extra() + desc_bytes, gen_bytes,
                            live_snap_->extra_offset() + desc_bytes);
                        gen_store_->set_compare(gen_cfg_.compare_max);  // nxL1 NWIIU_NX_GEN_COMPARE
                        gen_store_->set_shift_erase(gen_cfg_.shift_erase);  // nximport NWIIU_NX_GEN_SHIFT
                        std::fprintf(stderr, "nxgen: store %zu MiB, snapshot arena %zu MiB, min %u B, compare %u B\n",
                                     gen_bytes >> 20, arena_mb, gen_cfg_.min_bytes, gen_cfg_.compare_max);
                    }
                    // VERIFY with level 2: a record-time copy of the stage 2c
                    // ranges (vertex buffers up to 8 MB) that every renderer
                    // read is compared with (rthread::ReadCheck).
                    if (live_snap_level_ >= 2 && live_verify_)
                        live_shadow_ = std::make_unique<rthread::SnapArena>(size_t{256} << 20);
                }
                // ddfast NWIIU_DD_FAST=1|2 (default off): DrawDone waits only for
                // the newest queued command the guest could observe (dd_fast.h)
                dd_mode_ = ddfast::parse_mode(NWII_CACHED_GETENV("NWIIU_DD_FAST"));
#if defined(NWIIU_PLATFORM_SWITCH)
                // nxlive NWIIU_NX_LIVE_READ=off|verify|on (nx/live_read.h)
                nxlive_mode_ = nx::live::parse_mode(std::getenv("NWIIU_NX_LIVE_READ"));
                nxlive_kinds_mask_ = nx::live::parse_kinds(
                    std::getenv("NWIIU_NX_LIVE_READ_KINDS"),
                    nxlive_mode_ == nx::live::Mode::gen ? nx::live::kDefaultGenKinds : nx::live::kDefaultOnKinds);
                nxlive_cost_on_ = envparse::flag(std::getenv("NWIIU_NX_LIVE_COST"));
                if (nxlive_mode_ == nx::live::Mode::gen && (gen_map_ == nullptr || !gen_cfg_.fast)) {
                    std::fprintf(stderr, "nxlive: gen off (needs NWIIU_NX_GEN=1, write generations)\n");
                    nxlive_mode_ = nx::live::Mode::off;
                }
                if (nxlive_cost_on_)
                    std::fprintf(stderr, "nxcopy: NWIIU_NX_LIVE_COST=1 (guest copy cost line per 300 swaps)\n");
                if (nxlive_mode_ != nx::live::Mode::off && !live_snap_) {
                    std::fprintf(stderr, "nxlive: off (needs the render thread with NWIIU_RENDER_THREAD_SNAP>=1)\n");
                    nxlive_mode_ = nx::live::Mode::off;
                }
                if (nxlive_mode_ != nx::live::Mode::off)
                    std::fprintf(stderr, "nxlive: mode=%s kinds=0x%x (on: classes read live on the render thread, "
                                         "DrawDone waits for them)\n",
                                 nx::live::mode_name(nxlive_mode_), nxlive_kinds_mask_);
#endif
                if (dd_mode_ != 0 && (live_serial_ || frames != 0 || !live_snap_)) {
                    std::fprintf(stderr, "DD-FAST off: needs the threaded render thread, FRAMES=0 and "
                                         "NWIIU_RENDER_THREAD_SNAP>=1 (serial=%d frames=%u snap=%u)\n",
                                 live_serial_ ? 1 : 0, frames, live_snap_level_);
                    dd_mode_ = 0;
                }
                if (dd_mode_ == 2 && !so_guest_sync_) {
                    std::fprintf(stderr, "DD-FAST=2 needs NWIIU_SO_GUEST_SYNC=1 (safety net): using 1\n");
                    dd_mode_ = 1;
                }
                // ddcemu NWIIU_DD_SO_SYNC=1 (debug, =3 only): stream-out waits for execution again
                dd_so_sync_ = dd_mode_ == 3 && NWII_CACHED_GETENV("NWIIU_DD_SO_SYNC") != nullptr &&
                              NWII_CACHED_GETENV("NWIIU_DD_SO_SYNC")[0] == '1';
                // nxtitle NWIIU_DD_SURFACE_TRUST=N: a surface request the GPU handled
                // N times in a row is not a DrawDone blocker (dd_fast.h)
                dd_surface_trust_ = dd_mode_ != 0 && live_surf_async_ >= 2
                    ? ddfast::parse_surface_trust(NWII_CACHED_GETENV("NWIIU_DD_SURFACE_TRUST")) : 0u;
                if (dd_surface_trust_ != 0)
                    std::fprintf(stderr, "DD-SURFACE-TRUST on: streak=%u (handled copies/clears are GPU-only)\n",
                                 dd_surface_trust_);
                else if (ddfast::parse_surface_trust(NWII_CACHED_GETENV("NWIIU_DD_SURFACE_TRUST")) != 0)
                    std::fprintf(stderr, "DD-SURFACE-TRUST off: needs NWIIU_DD_FAST>=1 and "
                                         "NWIIU_RENDER_THREAD_SURF_ASYNC=2 (dd=%d surf_async=%u)\n",
                                 dd_mode_, static_cast<unsigned>(live_surf_async_));
                gx2_.set_render_live_dd([this] { dd_fence(); }, dd_mode_ != 0);
                // gx2async NWIIU_DD_SWAP=1 (=3 only): the swap fence keeps one frame in flight
                // nxsync NWIIU_DD_PIPE=1 (=3 only, switches DD_SWAP on): no dequeue wait at DrawDone
                dd_pipe_ = dd_mode_ == 3 && ddfast::parse_pipe(NWII_CACHED_GETENV("NWIIU_DD_PIPE"));
                if (dd_pipe_)
                    std::fprintf(stderr, "DD-PIPE on: DrawDone waits only for guest-visible commands, swap keeps one frame in flight\n");
                else if (ddfast::parse_pipe(NWII_CACHED_GETENV("NWIIU_DD_PIPE")))
                    std::fprintf(stderr, "DD-PIPE off: needs NWIIU_DD_FAST=3 in effect (mode=%d)\n", dd_mode_);
                if (const char* d = NWII_CACHED_GETENV("NWIIU_RT_DELAY_US")) {
                    rt_delay_us_ = static_cast<uint32_t>(std::min<unsigned long>(std::strtoul(d, nullptr, 10), 100000));
                    if (rt_delay_us_ != 0) std::fprintf(stderr, "RT-DELAY on: %u us per draw on the render thread (diag)\n", rt_delay_us_);
                }
                dd_swap_ = dd_mode_ == 3 && (dd_pipe_ || ddfast::parse_swap(NWII_CACHED_GETENV("NWIIU_DD_SWAP")));
                if (dd_swap_) {
                    gx2_.set_render_live_dd_swap([this] { dd_swap_fence(); });
                    std::fprintf(stderr, "DD-SWAP on: swap waits for the previous frame + guest-visible commands\n");
                } else if (NWII_CACHED_GETENV("NWIIU_DD_SWAP") != nullptr && ddfast::parse_swap(NWII_CACHED_GETENV("NWIIU_DD_SWAP"))) {
                    std::fprintf(stderr, "DD-SWAP off: needs NWIIU_DD_FAST=3 in effect (mode=%d)\n", dd_mode_);
                }
                if (dd_mode_ != 0)
                    std::fprintf(stderr, "DD-FAST on: mode=%d (%s)\n", dd_mode_,
                                 dd_mode_ == 3 ? (dd_so_sync_ ? "Cemu dequeue-ack, stream-out synced (DD_SO_SYNC)"
                                                              : "Cemu dequeue-ack, stream-out GPU-only")
                                 : dd_mode_ == 2 ? "stream-out writes exempt" : "strict");
                std::fprintf(stderr,
                             "RENDER-THREAD on: live reads, no snapshots, mode=%s verify=%d "
                             "frames_in_flight=%u ring=%zu surf_async=%d snap=%u snap_mb=%zu "
                             "snap_vtx_kb=%u read_check=%d snap_desc=%d vtx_range=%d yield=%d\n",
                             live_serial_ ? "serial" : "on", live_verify_ ? 1 : 0, frames,
                             live_ring_->capacity(), live_surf_async_, live_snap_level_,
                             live_snap_ ? live_snap_->capacity() >> 20 : size_t{0},
                             live_snap_vtx_max_ >> 10, live_shadow_ ? 1 : 0,
                             live_desc_ ? 1 : 0, vtx_range_on_ ? 1 : 0, live_yield_ ? 1 : 0);
            }
        }
    }

    ~WiiURenderer() {
        ra_stop();  // nxresolve1: the helper runs stage 1 on this renderer
        shader_async::shutdown_global();  // jobs reference this renderer
        if (async_) {
            gx2_.set_render_live_dd({});
            gx2_.set_render_live({}, {}, {});
            gx2_.set_async_render({}, {});
            std::lock_guard lock(async_mutex_);
            async_queue_.clear();
        }
        gx2_.attach_event_callback(nullptr, nullptr);
        if (auto* tail_cache = shcache::ShaderCache::instance(); tail_cache != nullptr)
            tail_cache->set_tail_hold_pump({});  // the pump captures this renderer
        if (prewarm_job_) prewarm_job_->cancel();  // a background prewarm: stop, do not finish the list
        prewarm_job_.reset();
        report_live_caches();
        framelog::drain();
        std::fprintf(stderr, "%s\n",
                     progress::live_count_line(progress::read(), swap_count_, "exit")
                         .c_str());
        inline_why_report();
        if (const auto snap = progress::read(); snap.stalls != 0) {
            std::fprintf(stderr, "SHADER-LIVE-SUMMARY stalls=%llu stall_ms=%llu\n",
                         static_cast<unsigned long long>(snap.stalls),
                         static_cast<unsigned long long>(snap.stall_ms));
        }
        for (const auto& [address, target] : targets_) {
            (void)address;
            SDL_DestroyTexture(target.texture);
        }
        try {
            scan_async_drain();
        } catch (...) {
        }
        for (auto& scan : scan_targets_) {
            SDL_DestroyTexture(scan.texture);
        }
        release_mfx_ring();
        SDL_DestroyTexture(movie_texture_);
        SDL_DestroyTexture(feedback_target_.texture);
        for (const auto& [key, texture] : textures_) {
            (void)key;
            SDL_DestroyTexture(texture);
        }
        menu_controls_.detach();
        gamepad_display_.shutdown();
        input_controls_.shutdown();
        SDL_DestroyAudioStream(audio_);
        SDL_DestroyRenderer(renderer_);
        gpu_.reset();
        SDL_DestroyWindow(window_);
        SDL_Quit();
    }

    // nxrdiet NWIIU_NX_RENDER_DIET (render_diet.h), default off.
    void diet_setup() {
        diet_ = renderdiet::parse(std::getenv("NWIIU_NX_RENDER_DIET"));
        const bool maps = (diet_ & renderdiet::kMaps) != 0;
        gpu_targets_.set_hints(maps);
        gpu_textures_.set_hints(maps);
        gpu_texture_used_.set_hints(maps);
        gpu_texture_sigs_.set_hints(maps);
        gpu_layered_sigs_.set_hints(maps);
        targets_.set_hints(maps);
        depth_targets_.set_hints(maps);
        gpu_sample_copies_.set_hints(maps);
        diet_cube_ = latte_cube_enabled();
        diet_array_ = latte_tex_array_enabled();
        diet_atest_ = latte_alpha_test_enabled();
        if (diet_ != 0) std::fprintf(stderr, "nxrdiet: bits=%u (hash=1 maps=2 use=4 flags=8)\n", diet_);
    }
    bool diet_flags() const { return (diet_ & renderdiet::kFlags) != 0; }
    bool cube_on() const { return diet_flags() ? diet_cube_ : latte_cube_enabled(); }
    bool tex_array_on() const { return diet_flags() ? diet_array_ : latte_tex_array_enabled(); }
    bool alpha_test_on() const { return diet_flags() ? diet_atest_ : latte_alpha_test_enabled(); }

    WiiURenderer(const WiiURenderer&) = delete;
    WiiURenderer& operator=(const WiiURenderer&) = delete;

    bool pump_events() {
        if (NWII_CACHED_GETENV("NWIIU_EVENT_PUMP_TRACE") != nullptr) {
            const uint64_t now = SDL_GetTicks();
            if (event_pump_ms_ != 0 && now - event_pump_ms_ > 100) {
                framelog::print("EVENT-PUMP gap_ms=%llu swap=%llu\n",
                             static_cast<unsigned long long>(now - event_pump_ms_),
                             static_cast<unsigned long long>(swap_count_));
            }
            event_pump_ms_ = now;
        }
        input_controls_.update_capture(menu_controls_);
        SDL_Event event;
        const bool poll = event_pump_.due();
        while (poll && SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT ||
                (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                 event.window.windowID == SDL_GetWindowID(window_))) {
                return false;
            }
            if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
                event.key.scancode == SDL_SCANCODE_F1 && !menu_controls_.attached() &&
                gamepad_display_.focused()) {
                gamepad_display_.cycle_layout();
            }
            // nustate (savestate.h, NWIIU_STATE=1): Shift+= (or F10) saves a state,
            // Shift+- (or F11 / Shift+F10) relaunches into the latest one. Mac F-keys
            // are often media keys, hence the Shift+= / Shift+- pair. Not passed to the pad.
            if (event.type == SDL_EVENT_KEY_DOWN && savestate::enabled()) {
                const SDL_Scancode sc = event.key.scancode;
                const bool shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
                const bool save_key = sc == SDL_SCANCODE_F10 && !shift;
                const bool load_key = sc == SDL_SCANCODE_F11 || (sc == SDL_SCANCODE_F10 && shift);
                const bool save_eq = sc == SDL_SCANCODE_EQUALS && shift;
                const bool load_minus = sc == SDL_SCANCODE_MINUS && shift;
                if (save_key || load_key || save_eq || load_minus) {
                    if (!event.key.repeat) {
                        if (load_key || load_minus) {
                            savestate::request_relaunch_latest();
                        } else {
                            savestate::request_save(save_eq ? "Shift+=" : "F10");
                        }
                    }
                    continue;
                }
            }
            input_controls_.handle(event, menu_controls_);
            if (!gamepad_display_.handle(event)) {
                handle_audio_button(event);
            }
        }
        apply_menu_controls();
        if (NWII_CACHED_GETENV("NWIIU_FRAME_TIMES") != nullptr ||
            NWII_CACHED_GETENV("NWIIU_CAPTURE_EXPERIMENT_FILE") != nullptr ||
            NWII_CACHED_GETENV("NWIIU_AUDIO_EXPERIMENT_FILE") != nullptr) {
            const int focused = gamepad_display_.focused();
            if (focused != capture_focus_last_) {
                capture_focus_last_ = focused;
                framelog::print("CAPTURE-FOCUS swap=%llu focused=%d\n",
                    static_cast<unsigned long long>(swap_count_), focused);
            }
        }
        cafe_.set_vpad_input(input_controls_.read(menu_controls_));
        return true;
    }

private:
    SDL_FRect audio_button_rect() const {
        int width = 0, height = 0;
        SDL_GetWindowSize(window_, &width, &height);
        return {std::max(8.0f, static_cast<float>(width) - 104.0f), 8.0f, 96.0f, 30.0f};
    }

    bool toggle_audio_mute() {
        const bool muted = !audio_muted_;
        if (!SDL_SetAudioStreamGain(audio_, muted ? 0.0f : 1.0f)) return false;
        audio_muted_ = muted;
        menu_controls_.set_muted(muted);
        if (NWII_CACHED_GETENV("NWIIU_AUDIO_TRACE") != nullptr) {
            std::fprintf(stderr, "AUDIO-MUTE muted=%u gain=%.1f\n",
                         unsigned(muted), SDL_GetAudioStreamGain(audio_));
        }
        return true;
    }

    void handle_audio_button(const SDL_Event& event) {
#ifdef NWIIU_PLATFORM_SWITCH
        (void)event;
        return;  // nxm3: the Mac window's Mute button is not part of the console picture (no mouse either)
#endif
        if (menu_controls_.attached()) return;
        if (event.type != SDL_EVENT_MOUSE_BUTTON_UP || event.button.button != SDL_BUTTON_LEFT ||
            event.button.windowID != SDL_GetWindowID(window_)) return;
        const SDL_FRect rect = audio_button_rect();
        const SDL_FPoint point{event.button.x, event.button.y};
        if (NWII_CACHED_GETENV("NWIIU_AUDIO_TRACE") != nullptr) {
            std::fprintf(stderr, "AUDIO-BUTTON x=%.1f y=%.1f hit=%u\n", point.x, point.y,
                         SDL_PointInRectFloat(&point, &rect));
        }
        if (SDL_PointInRectFloat(&point, &rect) && !toggle_audio_mute()) fail("SDL audio mute");
    }

    bool draw_audio_button() {
#ifdef NWIIU_PLATFORM_SWITCH
        return true;  // nxm3: this was the dark 96x30 box top-right on Switch (Mac hides it via the native menu)
#endif
        if (menu_controls_.attached()) return true;
        int width = 0, height = 0, output_width = 0, output_height = 0;
        if (!SDL_GetWindowSize(window_, &width, &height) || width <= 0 || height <= 0 ||
            !SDL_GetCurrentRenderOutputSize(renderer_, &output_width, &output_height)) return false;
        float old_x = 1, old_y = 1;
        SDL_GetRenderScale(renderer_, &old_x, &old_y);
        Uint8 r = 0, g = 0, b = 0, a = 0;
        SDL_GetRenderDrawColor(renderer_, &r, &g, &b, &a);
        const SDL_FRect rect = audio_button_rect();
        const bool ok = SDL_SetRenderScale(renderer_, float(output_width) / width, float(output_height) / height) &&
            SDL_SetRenderDrawColor(renderer_, 32, 35, 42, 255) &&
            SDL_RenderFillRect(renderer_, &rect) &&
            SDL_SetRenderDrawColor(renderer_, 235, 237, 240, 255) &&
            SDL_RenderRect(renderer_, &rect) &&
            SDL_RenderDebugText(renderer_, rect.x + 10, rect.y + 11, audio_muted_ ? "Unmute" : "Mute");
        SDL_SetRenderScale(renderer_, old_x, old_y);
        SDL_SetRenderDrawColor(renderer_, r, g, b, a);
        return ok;
    }

    struct Target {
        SDL_Texture* texture{};
        uint32_t width{};
        uint32_t height{};
        bool static_texture{};
        std::vector<uint8_t> pixels;
        // pm-mfx NWIIU_UPSCALE_ZEROCOPY: when set, the frame to present is this
        // (non-owning) IOSurface ring texture instead of `texture`; `pixels`
        // then hold the 1x frame (dumps read the surface back).
        SDL_Texture* present{};
        uint64_t revision{};
        uint64_t source_swap{};
        SDL_GPUTexture* direct{}; // borrowed only while texture owns it
    };

    struct Surface {
        uint32_t width{};
        uint32_t height{};
        uint32_t format{};
        uint32_t image_size{};
        uint32_t image{};
        uint32_t mode{};
        uint32_t swizzle{};
        uint32_t pitch{};
        uint32_t component_map{};
        uint32_t color_slice{};
    };

    [[noreturn]] static void fail(const char* operation) {
        throw std::runtime_error(std::string{operation} + ": " +
                                 SDL_GetError());
    }

    static float as_float(uint32_t value) {
        return std::bit_cast<float>(value);
    }

    // csrender stage 2b: a descriptor word, from the by-value copies of the
    // surface request being executed when they cover it, else guest memory.
    // Scope a texture view to one sampler. Only descriptor words are read
    // from the bound copy, even when the game reuses the address for a slot.
    mutable const Gx2DescriptorCopy* texture_view_{};
    struct TextureView {
        const Gx2DescriptorCopy*& active;
        const Gx2DescriptorCopy* previous;
        TextureView(const Gx2DescriptorCopy*& view, const Gx2DescriptorCopy* copy)
            : active(view), previous(std::exchange(active, copy)) {}
        ~TextureView() { active = previous; }
    };
    // nxresolves2 desc: stage 2's captured_span. With the helper's span memo for this draw (s2_memo_), the pointer
    // it found in the same command's snapshot view; else (and for keys it does not hold) the snapshot search.
    const uint8_t* cap_span(uint32_t address, uint32_t bytes) const {
        if (s2_memo_ != nullptr) [[unlikely]] return cap_span_memo(address, bytes);
        return mem_.captured_span(address, bytes);
    }
    const uint8_t* cap_span_memo(uint32_t address, uint32_t bytes) const {
        const uint8_t* p = nullptr;
        const bool hit = s2_memo_->find(address, bytes, p);
        if (!s2_.verify) {
            if (hit) {
                ++s2k_.r_span_hits;
                return p;
            }
            ++s2k_.r_span_miss;
            return mem_.captured_span(address, bytes);
        }
        const uint8_t* q = mem_.captured_span(address, bytes);  // verify: today's answer, drawn with
        if (hit) {
            ++s2k_.r_verified;
            if (p != q) s2_bad("desc", address);
        }
        return q;
    }
    uint32_t desc_read32(uint32_t address) const {
        rd32census::DescScope rd32_scope;  // nxsnapspan census tag
        if (texture_view_ && texture_view_->covers(address, 4))
            return texture_view_->be32(address);
        if (desc_overlay_ != nullptr) [[unlikely]] {
            for (const auto& copy : *desc_overlay_)
                if (copy.covers(address, 4)) return copy.be32(address);
        }
        return mem_.read32(address, 0);
    }
    // nxsnapspan NWIIU_NX_SNAPSPAN: the words of one descriptor from ONE lookup (RenderMemory::struct_span), as
    // surface() does, when no bound / per-operation copy has precedence. Else (and for the check in verify) the
    // per-word desc_read32.
    struct DescWords {
        const WiiURenderer* r;
        uint32_t base;
        const uint8_t* p;
        bool verify;
        uint32_t operator()(uint32_t offset) const {
            if (p == nullptr) return r->desc_read32(base + offset);
            const uint32_t v = snapspan::be32(p + offset);
            if (!verify) return v;
            const uint32_t w = r->desc_read32(base + offset);
            if (w != v) snapspan::note_bad(1);
            return w;
        }
    };
    DescWords desc_words(uint32_t descriptor, uint32_t bytes) const {
        const uint8_t* p = nullptr;
        if (snapspan::on() && !texture_view_ && !desc_overlay_) [[unlikely]] {
            p = mem_.struct_span(descriptor, bytes);
            if (p != nullptr) snapspan::note_used(bytes / 4);
            else snapspan::note_fallback();
        }
        return {this, descriptor, p, p != nullptr && snapspan::verify()};
    }
    Surface surface(uint32_t descriptor, bool texture = true) const {
        rd32census::DescScope rd32_scope;  // nxsnapspan census tag
        // A GX2 surface reads eight or nine words of the same queued
        // descriptor. Resolve its range once while the command owns it.
        // Bound and per-operation copies still have precedence over it.
        if (!texture_view_ && !desc_overlay_) {
            if (const auto* data = cap_span(descriptor, texture ? 0x88 : 0x40)) {  // nxresolves2 desc
                const auto word = [data](size_t offset) -> uint32_t {
                    const auto* p = data + offset;
                    return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) |
                           (uint32_t{p[2]} << 8) | p[3];
                };
                return {word(0x04), word(0x08), word(0x14), word(0x20), word(0x24),
                        word(0x30), word(0x34), word(0x3C), texture ? word(0x84) : 0u};
            }
            // nxsnapspan: not captured whole; live in one lookup when no captured range touches it
            if (snapspan::on()) [[unlikely]] {
                const auto dw = desc_words(descriptor, texture ? 0x88 : 0x40);
                if (dw.p != nullptr)
                    return {dw(0x04), dw(0x08), dw(0x14), dw(0x20), dw(0x24),
                            dw(0x30), dw(0x34), dw(0x3C), texture ? dw(0x84) : 0u};
            }
        }
        return {
            desc_read32(descriptor + 0x04),
            desc_read32(descriptor + 0x08),
            desc_read32(descriptor + 0x14),
            desc_read32(descriptor + 0x20),
            desc_read32(descriptor + 0x24),
            desc_read32(descriptor + 0x30),
            desc_read32(descriptor + 0x34),
            desc_read32(descriptor + 0x3C),
            texture ? desc_read32(descriptor + 0x84) : 0u,
        };
    }
    Surface pixel_surface(const Gx2State& state, size_t slot) const {
        const uint32_t address = state.pixel_texture_addresses.at(slot);
        if (!address) return {};
        TextureView view(texture_view_, state.pixel_bindings.get(slot, address));
        return surface(address);
    }
    // wwhd6 NWIIU_RT_MIP: the surface a descriptor describes at mip `level`
    // (smaller size, the level's own key address). Level 0 = surface().
    Surface surface_level(uint32_t descriptor, uint32_t level) const {
        rd32census::DescScope rd32_scope;  // nxsnapspan census tag
        Surface value = surface(descriptor);
        if (level == 0) {
            return value;
        }
        const auto dw = desc_words(descriptor, 0x74);  // nxsnapspan: mip pointer + offsets in one lookup
        const uint32_t mip_ptr = dw(0x2C);
        const uint32_t offset0 = dw(0x40);
        const uint32_t offset_n = dw(0x40 + 4u * std::min(level - 1u, 12u));
        value.image = rt_mip_image(value.image, value.image_size, mip_ptr, level,
                                   offset0, offset_n);
        value.width = rt_mip_dim(value.width, level);
        value.height = rt_mip_dim(value.height, level);
        return value;
    }
    // The six MRT outputs of a cubemap pass can all share an address.
    // GX2ColorBuffer selects the face and mip independently.
    Surface color_surface(uint32_t descriptor) const {
        rd32census::Scope rd32_scope(rd32census::kTarget);  // nxsnapspan census tag
        if (!descriptor) return {};
        const auto dw = desc_words(descriptor, 0x80);  // nxsnapspan: view words in one lookup
        auto value = surface_level(descriptor, rt_mip_on_ ? dw(0x74) : 0);
        const auto dim = dw(0);
        if (color_array_on_ && dim == kGx2SurfaceDim2DArray) {
            const auto slice = dw(0x78);
            if (rt_color_array_view(dim, dw(0x0C), slice, dw(0x7C)))
                value.color_slice = slice + 1;
        } else if ((cube_on() && dim == 3u) || (tex_array_on() && dim == 2u)) {
            const auto layers = dw(0x0C);
            const auto slice = dw(0x78);
            if (slice < layers && (dim == 2u || gx2_cube_faces(layers))) value.color_slice = slice + 1;
        }
        return value;
    }
    using TargetKey = Gx2RtKey;
    using TextureKey = std::pair<TargetKey, uint32_t>;

    static TargetKey target_key(const Surface& value) {
        return {value.image, value.width, value.height, value.format,
                value.image_size, value.mode, value.swizzle, value.pitch, value.color_slice};
    }
    static TextureKey texture_key(const Surface& value) {
        return {target_key(value), value.component_map};
    }

    // pmgrain: shared addrlib element order (runtime/latte_tiling.h).
    static uint32_t tiled_offset(uint32_t x, uint32_t y, uint32_t pitch,
                                 uint32_t mode, uint32_t swizzle,
                                 uint32_t bytes_per_element) {
        return latte::tile_legacy()
                   ? latte::legacy_renderer_offset(x, y, pitch, mode, swizzle,
                                                   bytes_per_element)
                   : latte::tiled_offset(x, y, pitch, mode, swizzle,
                                         bytes_per_element);
    }

    static std::array<uint8_t, 4> rgb565(uint16_t value) {
        return {
            static_cast<uint8_t>(((value >> 11) & 31u) * 255u / 31u),
            static_cast<uint8_t>(((value >> 5) & 63u) * 255u / 63u),
            static_cast<uint8_t>((value & 31u) * 255u / 31u),
            255,
        };
    }

    template <uint32_t BlockBytes, typename Decode>
    void decode_bc_blocks(const Surface& surface, std::vector<uint8_t>& pixels,
                          Decode decode) const {
        const uint32_t block_pitch = surface.pitch;
        const uint32_t block_width = (surface.width + 3) / 4;
        const uint32_t block_height = (surface.height + 3) / 4;
        for (uint32_t by = band_lo(); by < std::min(block_height, band_hi()); ++by) {
            for (uint32_t bx = 0; bx < block_width; ++bx) {
                const uint32_t offset = tiled_offset(
                    bx, by, block_pitch, surface.mode, surface.swizzle, BlockBytes);
                if (offset > surface.image_size || BlockBytes > surface.image_size - offset) {
                    throw std::runtime_error("BC color block exceeds GX2 surface");
                }
                std::array<uint8_t, BlockBytes> block{};
                for (uint32_t i = 0; i < block.size(); ++i) {
                    block[i] =
                        src8(surface.image + offset + i);
                }
                bcn_store_block(decode(block.data()), bx, by, surface.width,
                                surface.height, pixels.data());
            }
        }
    }

    void decode_bc3(const Surface& surface, std::vector<uint8_t>& pixels) const {
        const uint32_t block_width = (surface.width + 3) / 4;
        const uint32_t block_height = (surface.height + 3) / 4;
        for (uint32_t by = band_lo(); by < std::min(block_height, band_hi()); ++by) {
            for (uint32_t bx = 0; bx < block_width; ++bx) {
                const uint32_t offset = tiled_offset(
                    bx, by, surface.pitch, surface.mode, surface.swizzle, 16);
                if (offset + 16 > surface.image_size) {
                    throw std::runtime_error("BC3 block exceeds GX2 surface");
                }
                std::array<uint8_t, 16> block{};
                for (uint32_t i = 0; i < block.size(); ++i) {
                    block[i] =
                        src8(surface.image + offset + i);
                }

                std::array<uint8_t, 8> alpha{block[0], block[1]};
                if (alpha[0] > alpha[1]) {
                    for (uint32_t i = 1; i <= 6; ++i) {
                        alpha[i + 1] = static_cast<uint8_t>(
                            ((7u - i) * alpha[0] + i * alpha[1]) / 7u);
                    }
                } else {
                    for (uint32_t i = 1; i <= 4; ++i) {
                        alpha[i + 1] = static_cast<uint8_t>(
                            ((5u - i) * alpha[0] + i * alpha[1]) / 5u);
                    }
                    alpha[6] = 0;
                    alpha[7] = 255;
                }
                uint64_t alpha_indices = 0;
                for (uint32_t i = 0; i < 6; ++i) {
                    alpha_indices |=
                        static_cast<uint64_t>(block[i + 2]) << (8u * i);
                }

                const uint16_t c0 =
                    static_cast<uint16_t>(block[8] | (block[9] << 8));
                const uint16_t c1 =
                    static_cast<uint16_t>(block[10] | (block[11] << 8));
                std::array<std::array<uint8_t, 4>, 4> colors{
                    rgb565(c0), rgb565(c1), {}, {}};
                for (uint32_t component = 0; component < 3; ++component) {
                    colors[2][component] = static_cast<uint8_t>(
                        (2u * colors[0][component] + colors[1][component]) /
                        3u);
                    colors[3][component] = static_cast<uint8_t>(
                        (colors[0][component] + 2u * colors[1][component]) /
                        3u);
                }
                const uint32_t color_indices =
                    static_cast<uint32_t>(block[12]) |
                    (static_cast<uint32_t>(block[13]) << 8) |
                    (static_cast<uint32_t>(block[14]) << 16) |
                    (static_cast<uint32_t>(block[15]) << 24);
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 4; ++x) {
                        const uint32_t px = bx * 4 + x;
                        const uint32_t py = by * 4 + y;
                        if (px >= surface.width || py >= surface.height) {
                            continue;
                        }
                        const uint32_t pixel = y * 4 + x;
                        const auto& color =
                            colors[(color_indices >> (2u * pixel)) & 3u];
                        const size_t destination =
                            (static_cast<size_t>(py) * surface.width + px) * 4;
                        std::copy_n(color.begin(), 3,
                                    pixels.begin() + destination);
                        pixels[destination + 3] =
                            alpha[(alpha_indices >> (3u * pixel)) & 7u];
                    }
                }
            }
        }
    }

    void decode_bc4(const Surface& surface, std::vector<uint8_t>& pixels) const {

        const uint32_t block_pitch = surface.pitch;
        const uint32_t block_width = (surface.width + 3) / 4;
        const uint32_t block_height = (surface.height + 3) / 4;
        for (uint32_t by = band_lo(); by < std::min(block_height, band_hi()); ++by) {
            for (uint32_t bx = 0; bx < block_width; ++bx) {
                const uint32_t offset = tiled_offset(
                    bx, by, block_pitch, surface.mode, surface.swizzle, 8);
                if (offset + 8 > surface.image_size) {
                    throw std::runtime_error("BC4 block exceeds GX2 surface");
                }
                std::array<uint8_t, 8> block{};
                for (uint32_t i = 0; i < block.size(); ++i) {
                    block[i] =
                        src8(surface.image + offset + i);
                }
                std::array<uint8_t, 8> values{block[0], block[1]};
                if (block[0] > block[1]) {
                    for (uint32_t i = 1; i <= 6; ++i) {
                        values[i + 1] = static_cast<uint8_t>(
                            ((7u - i) * block[0] + i * block[1]) / 7u);
                    }
                } else {
                    for (uint32_t i = 1; i <= 4; ++i) {
                        values[i + 1] = static_cast<uint8_t>(
                            ((5u - i) * block[0] + i * block[1]) / 5u);
                    }
                    values[6] = 0;
                    values[7] = 255;
                }
                uint64_t indices = 0;
                for (uint32_t i = 0; i < 6; ++i) {
                    indices |= static_cast<uint64_t>(block[i + 2]) << (8u * i);
                }
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 4; ++x) {
                        const uint32_t px = bx * 4 + x;
                        const uint32_t py = by * 4 + y;
                        if (px >= surface.width || py >= surface.height) {
                            continue;
                        }
                        const uint8_t value =
                            values[(indices >> (3u * (y * 4 + x))) & 7u];
                        const size_t destination =
                            (static_cast<size_t>(py) * surface.width + px) * 4;
                        pixels[destination + 0] = value;
                        pixels[destination + 1] = 0;
                        pixels[destination + 2] = 0;
                        pixels[destination + 3] = 255;
                    }
                }
            }
        }
    }

    // pmstreak: instance-rate fetches (see the vertex stream builder).
    static bool instance_fetch_on() {
        static const bool on =
            drawprep::instance_fetch_enabled(NWII_CACHED_GETENV("NWIIU_INSTANCE_FETCH"));
        return on;
    }
    // tphd-ingame NWIIU_PRIM_LINES=1 (default off; tphd profile): GX2 line
    // list / strip / loop draws use a line-list pipeline (raster key bit 57)
    // instead of being skipped. Needs NWIIU_RASTER_STATE (the bit rides on the
    // raster key); points stay skipped.
    static bool prim_lines_on() {
        static const bool on = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_PRIM_LINES");
            return v != nullptr && v[0] != '\0' && v[0] != '0';
        }();
        return on;
    }
    bool draws_lines(uint32_t mode) const {
        return prim_lines_on() && raster_on_ && gpu_->depth_supported() &&
               drawprep::line_expandable(mode);
    }
    static bool instancing_on() {
        static const bool on = instance_fetch_on() &&
                               drawprep::instancing_enabled(NWII_CACHED_GETENV("NWIIU_INSTANCING"));
        return on;
    }
    uint64_t deinstanced_draws_ = 0;
    static const std::vector<LatteVertexInput>& no_vertex_inputs() {
        static const std::vector<LatteVertexInput> none;
        return none;
    }
    static const std::vector<LatteFetchRate>& no_fetch_rates() {
        static const std::vector<LatteFetchRate> none;
        return none;
    }
    static bool instance_rate_input(const std::vector<LatteFetchRate>& rates,
                                    uint32_t semantic) {
        for (const auto& r : rates)
            if (r.semantic == semantic) return r.instance;
        return false;
    }
    drawprep::FetchRateCache fetch_rate_cache_;
    std::vector<uint8_t> fetch_program_;
    const std::vector<LatteFetchRate>& fetch_rates(const Gx2State& state) {
        rd32census::Scope rd32_scope(rd32census::kFetch);  // nxsnapspan census tag
        const RenderMemory& m1 = s1mem();  // nxresolve1: S1 reads the resolving command's memory
        const uint32_t fs = state.fetch_shader_address;
        if (fs == 0) return no_fetch_rates();
        const uint32_t size = m1.read32(fs + 8, 0);
        const uint32_t address = m1.read32(fs + 12, 0);
        if (size == 0 || size > 0x10000) return no_fetch_rates();
        return drawprep::cached_fetch_rates(m1, fetch_rate_cache_, fetch_program_, fs, address, size,
                                            nx_shader_bulk_);
    }

    // pmspike NWIIU_TEX_FAST_DECODE=1: decoders read the surface from one bulk
    // copy (src8) and large BC textures decode in block-row bands on threads.
    struct DecodeSrc {
        uint32_t base = 0, size = 0;
        const uint8_t* data = nullptr;
        uint32_t lo = 0, hi = 0xFFFFFFFFu;
    };
    static DecodeSrc& decode_src() {
        static thread_local DecodeSrc s;
        return s;
    }
    static uint32_t band_lo() { return decode_src().lo; }
    static uint32_t band_hi() { return decode_src().hi; }
    uint8_t src8(uint32_t address) const {
        const DecodeSrc& s = decode_src();
        if (s.data != nullptr && address - s.base < s.size) return s.data[address - s.base];
        return mem_.read8(address, 0);
    }
    static uint64_t count_byte_diffs(const std::vector<uint8_t>& a,
                                     const std::vector<uint8_t>& b) {
        return framecost::count_byte_diffs(a.data(), a.size(), b.data(), b.size());
    }
    static bool tex_fast_decode_on() {
        static const bool on = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_TEX_FAST_DECODE");
            return v != nullptr && v[0] != '\0' && v[0] != '0';  // =0 opts out of the profile
        }();
        return on;
    }

    // pmvisual NWIIU_TEX_SNORM=1: BC5 with the GX2 snorm number format (0x200).
    static bool snorm_bc5(const Surface& surface) {
        static const bool on = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_TEX_SNORM");
            return v && *v && *v != '0';
        }();
        return on && (surface.format & 0x3Fu) == 0x35 &&
               (surface.format & 0x200u) != 0;
    }

    void decode_bc5(const Surface& surface, std::vector<uint8_t>& pixels) const {
        const uint32_t block_width = (surface.width + 3) / 4;
        const uint32_t block_height = (surface.height + 3) / 4;
        for (uint32_t by = band_lo(); by < std::min(block_height, band_hi()); ++by) {
            for (uint32_t bx = 0; bx < block_width; ++bx) {
                const uint32_t offset = tiled_offset(
                    bx, by, surface.pitch, surface.mode, surface.swizzle, 16);
                if (offset + 16 > surface.image_size) {
                    throw std::runtime_error("BC5 block exceeds GX2 surface");
                }
                std::array<uint8_t, 16> block{};
                for (uint32_t i = 0; i < block.size(); ++i) {
                    block[i] =
                        src8(surface.image + offset + i);
                }
                const auto channel = [&block](uint32_t base) {
                    std::array<uint8_t, 8> values{
                        block[base], block[base + 1]};
                    if (values[0] > values[1]) {
                        for (uint32_t i = 1; i <= 6; ++i) {
                            values[i + 1] = static_cast<uint8_t>(
                                ((7u - i) * values[0] + i * values[1]) / 7u);
                        }
                    } else {
                        for (uint32_t i = 1; i <= 4; ++i) {
                            values[i + 1] = static_cast<uint8_t>(
                                ((5u - i) * values[0] + i * values[1]) / 5u);
                        }
                        values[6] = 0;
                        values[7] = 255;
                    }
                    uint64_t indices = 0;
                    for (uint32_t i = 0; i < 6; ++i) {
                        indices |= static_cast<uint64_t>(block[base + 2 + i])
                                   << (8u * i);
                    }
                    return std::pair{values, indices};
                };
                if (snorm_bc5(surface)) {
                    // pmvisual NWIIU_TEX_SNORM: BC5_SNORM normal map -> int8
                    // bytes for an R8G8B8A8_SNORM upload.
                    const auto r = decode_bcn_channel(block.data(), true);
                    const auto g = decode_bcn_channel(block.data() + 8, true);
                    for (uint32_t y = 0; y < 4; ++y) {
                        for (uint32_t x = 0; x < 4; ++x) {
                            const uint32_t px = bx * 4 + x;
                            const uint32_t py = by * 4 + y;
                            if (px >= surface.width || py >= surface.height) {
                                continue;
                            }
                            const size_t d =
                                (static_cast<size_t>(py) * surface.width + px) * 4;
                            pixels[d + 0] = r[y * 4 + x];
                            pixels[d + 1] = g[y * 4 + x];
                            pixels[d + 2] = 0;
                            pixels[d + 3] = 127;
                        }
                    }
                    continue;
                }
                const auto [red, red_indices] = channel(0);
                const auto [green, green_indices] = channel(8);
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 4; ++x) {
                        const uint32_t px = bx * 4 + x;
                        const uint32_t py = by * 4 + y;
                        if (px >= surface.width || py >= surface.height) {
                            continue;
                        }
                        const uint32_t shift = 3u * (y * 4 + x);
                        const size_t destination =
                            (static_cast<size_t>(py) * surface.width + px) * 4;
                        pixels[destination + 0] =
                            red[(red_indices >> shift) & 7u];
                        pixels[destination + 1] =
                            green[(green_indices >> shift) & 7u];
                        pixels[destination + 2] = 0;
                        pixels[destination + 3] = 255;
                    }
                }
            }
        }
    }

    void decode_rgba8(const Surface& surface,
                      std::vector<uint8_t>& pixels) const {
        const auto& snapshot = decode_src();
        if (snapshot.data && snapshot.base == surface.image &&
            (surface.format & 0x3fu) == 0x1a && !latte::tile_legacy() &&
            latte::copy_tiled_rgba8({snapshot.data, snapshot.size}, pixels,
                                    surface.width, surface.height, surface.pitch,
                                    surface.mode, surface.swizzle)) return;
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 4);
                if (source + 4 > surface.image_size) {
                    throw std::runtime_error(
                        "RGBA8 pixel exceeds GX2 surface");
                }
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                const uint8_t c0 =
                    src8(surface.image + source);
                const uint8_t c1 =
                    src8(surface.image + source + 1);
                const uint8_t c2 =
                    src8(surface.image + source + 2);
                pixels[destination] =
                    (surface.format & 0x3Fu) == 0x19 ? c2 : c0;
                pixels[destination + 1] = c1;
                pixels[destination + 2] =
                    (surface.format & 0x3Fu) == 0x19 ? c0 : c2;
                pixels[destination + 3] =
                    src8(surface.image + source + 3);
            }
        }
    }

    void decode_rg8(const Surface& surface,
                    std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 2);
                if (source + 2 > surface.image_size) {
                    throw std::runtime_error("RG8 pixel exceeds GX2 surface");
                }
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] =
                    mem_.read8(surface.image + source, 0);
                pixels[destination + 1] =
                    mem_.read8(surface.image + source + 1, 0);
                pixels[destination + 2] = 0;
                pixels[destination + 3] = 255;
            }
        }
    }

    // tphd-gx2: R4_G4 (0x02) / R5_G6_B5 (0x08), gx2_format.h converters.
    void decode_r4g4(const Surface& surface, std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 1);
                if (source >= surface.image_size) {
                    throw std::runtime_error("R4G4 pixel exceeds GX2 surface");
                }
                const uint8_t texel = src8(surface.image + source);
                const auto rgba = tex_r4g4_swap_ ? r4g4_to_rgba8_sampled(texel) : r4g4_to_rgba8(texel);
                std::memcpy(pixels.data() + (static_cast<size_t>(y) * surface.width + x) * 4,
                            rgba.data(), 4);
            }
        }
    }

    void decode_r5g6b5(const Surface& surface, std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 2);
                if (source + 2 > surface.image_size) {
                    throw std::runtime_error("R5G6B5 pixel exceeds GX2 surface");
                }
                const auto texel = static_cast<uint16_t>(
                    src8(surface.image + source) | (src8(surface.image + source + 1) << 8));
                const auto rgba = r5g6b5_to_rgba8(texel);
                std::memcpy(pixels.data() + (static_cast<size_t>(y) * surface.width + x) * 4,
                            rgba.data(), 4);
            }
        }
    }

    void decode_r16(const Surface& surface,
                    std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 2);
                if (source + 2 > surface.image_size) {
                    throw std::runtime_error("R16 pixel exceeds GX2 surface");
                }
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] = unorm16_to_8(
                    mem_.read8(surface.image + source, 0),
                    mem_.read8(surface.image + source + 1, 0));
                pixels[destination + 1] = 0;
                pixels[destination + 2] = 0;
                pixels[destination + 3] = 255;
            }
        }
    }

    void decode_r8(const Surface& surface,
                   std::vector<uint8_t>& pixels) const {
        const auto& snapshot = decode_src();
        if (snapshot.data && snapshot.base == surface.image &&
            snapshot.size == surface.image_size && !latte::tile_legacy() &&
            latte::expand_r8({snapshot.data, snapshot.size}, pixels,
                             surface.width, surface.height, surface.pitch,
                             surface.mode, surface.swizzle)) return;
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 1);
                if (source >= surface.image_size) {
                    throw std::runtime_error("R8 pixel exceeds GX2 surface");
                }
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] =
                    src8(surface.image + source);
                pixels[destination + 1] = 0;
                pixels[destination + 2] = 0;
                pixels[destination + 3] = 255;
            }
        }
    }

    void decode_rgba32f(const Surface& value, std::vector<uint8_t>& pixels,
                        HostFormat output = HostFormat::rgba8) const {
        if (value.format != 0x823u) {
            throw std::runtime_error("unsupported sampled GX2 texture format " +
                                     std::to_string(value.format));
        }
        decode_gx2_rgba32f(value.width, value.height, value.pitch, value.mode,
                           value.swizzle, value.image, value.image_size, value.component_map,
                           output, pixels, [&](uint32_t address, std::span<uint8_t> bytes) {
                               mem_.read_bytes(address, bytes, 0);
                           });
    }

    void decode_r32_float(const Surface& surface,
                          std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 4);
                if (source + 4 > surface.image_size) {
                    throw std::runtime_error(
                        "R32 float pixel exceeds GX2 surface");
                }
                const float sample = std::bit_cast<float>(
                    mem_.read32(surface.image + source, 0));
                const uint8_t value = static_cast<uint8_t>(
                    std::clamp(sample, 0.0f, 1.0f) * 255.0f);
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] = value;
                pixels[destination + 1] = 0;
                pixels[destination + 2] = 0;
                pixels[destination + 3] = 255;
            }
        }
    }

    static float decode_half_float(uint16_t value) {
        const bool negative = (value & 0x8000u) != 0;
        const uint32_t exponent = (value >> 10) & 0x1Fu;
        const uint32_t mantissa = value & 0x3FFu;
        float decoded{};
        if (exponent == 0) {
            decoded = std::ldexp(static_cast<float>(mantissa), -24);
        } else if (exponent == 0x1Fu) {
            decoded = mantissa == 0
                          ? std::numeric_limits<float>::infinity()
                          : std::numeric_limits<float>::quiet_NaN();
        } else {
            decoded = std::ldexp(
                1.0f + static_cast<float>(mantissa) / 1024.0f,
                static_cast<int>(exponent) - 15);
        }
        return negative ? -decoded : decoded;
    }

    void decode_r16g16_float(const Surface& surface,
                             std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 4);
                if (source + 4 > surface.image_size) {
                    throw std::runtime_error(
                        "RG16 float pixel exceeds GX2 surface");
                }
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] = float_to_unorm8(decode_half_float(
                    mem_.read16(surface.image + source, 0)));
                pixels[destination + 1] = float_to_unorm8(decode_half_float(
                    mem_.read16(surface.image + source + 2, 0)));
                pixels[destination + 2] = 0;
                pixels[destination + 3] = 255;
            }
        }
    }

    void decode_r24_unorm_x8(const Surface& surface,
                             std::vector<uint8_t>& pixels) const {
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 4);
                if (source + 4 > surface.image_size) {
                    throw std::runtime_error(
                        "R24_UNORM_X8 pixel exceeds GX2 surface");
                }
                const uint32_t packed =
                    mem_.read32(surface.image + source, 0);
                const uint8_t depth = static_cast<uint8_t>(
                    ((packed >> 8) * 255u + 0x7FFFFFu) / 0xFFFFFFu);
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] = depth;
                pixels[destination + 1] = 0;
                pixels[destination + 2] = 0;
                pixels[destination + 3] = 255;
            }
        }
    }

    static float decode_unsigned_float(uint32_t value,
                                       uint32_t mantissa_bits) {
        const uint32_t mantissa_mask = (1u << mantissa_bits) - 1u;
        const uint32_t mantissa = value & mantissa_mask;
        const uint32_t exponent = (value >> mantissa_bits) & 0x1Fu;
        if (exponent == 0) {
            return std::ldexp(static_cast<float>(mantissa),
                              -14 - static_cast<int>(mantissa_bits));
        }
        if (exponent == 0x1Fu) {
            return mantissa == 0 ? std::numeric_limits<float>::infinity()
                                 : std::numeric_limits<float>::quiet_NaN();
        }
        const float significand =
            1.0f + static_cast<float>(mantissa) /
                       static_cast<float>(1u << mantissa_bits);
        return std::ldexp(significand, static_cast<int>(exponent) - 15);
    }

    static uint8_t float_to_unorm8(float value) {
        if (std::isnan(value)) {
            return 0;
        }
        return static_cast<uint8_t>(
            std::clamp(value, 0.0f, 1.0f) * 255.0f);
    }

    void decode_r11g11b10_float(const Surface& surface,
                                std::vector<uint8_t>& pixels) const {
        // GX2_SURFACE_FORMAT_FLOAT_R11_G11_B10 (0x816) packs unsigned R11,
        // G11, and B10 floating-point channels into one 32-bit word.
        for (uint32_t y = 0; y < surface.height; ++y) {
            for (uint32_t x = 0; x < surface.width; ++x) {
                const uint32_t source = tiled_offset(
                    x, y, surface.pitch, surface.mode, surface.swizzle, 4);
                if (source + 4 > surface.image_size) {
                    throw std::runtime_error(
                        "R11G11B10 pixel exceeds GX2 surface");
                }
                const uint32_t packed = mem_.read32(surface.image + source, 0);
                const float red =
                    decode_unsigned_float(packed & 0x7FFu, 6);
                const float green =
                    decode_unsigned_float((packed >> 11) & 0x7FFu, 6);
                const float blue =
                    decode_unsigned_float((packed >> 22) & 0x3FFu, 5);
                const size_t destination =
                    (static_cast<size_t>(y) * surface.width + x) * 4;
                pixels[destination + 0] = float_to_unorm8(red);
                pixels[destination + 1] = float_to_unorm8(green);
                pixels[destination + 2] = float_to_unorm8(blue);
                pixels[destination + 3] = 255;
            }
        }
    }

    static void apply_component_map(uint32_t component_map,
                                    std::vector<uint8_t>& pixels,
                                    uint8_t one = 255) {
        // pmspike2 NWIIU_TEX_COMP_FAST=1: identity maps return at once, others
        // remap whole texel words (gx2_bcn.h; byte-identical to the reference).
        static const bool fast = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_TEX_COMP_FAST");
            return v != nullptr && v[0] != '\0' && v[0] != '0';
        }();
        if (fast) {
            component_map_fast(component_map, pixels.data(), pixels.size(), one);
        } else {
            component_map_reference(component_map, pixels.data(), pixels.size(), one);
        }
    }

    SDL_Texture* sampled_texture(uint32_t descriptor) {
        if (descriptor == 0) {
            return nullptr;
        }
        const auto value = surface(descriptor);
        if (!valid_gx2_texture_extent(value.width, value.height)) return nullptr;
        if (const auto target = targets_.find(target_key(value));
            target != targets_.end()) {
            return target->second.texture;
        }
        const auto key = texture_key(value);
        if (const auto texture = textures_.find(key);
            texture != textures_.end()) {
            return texture->second;
        }
        std::vector<uint8_t> pixels(
            static_cast<size_t>(value.width) * value.height * 4);
        switch (value.format & 0x3Fu) {
        case 0x01:
            decode_r8(value, pixels);
            break;
        case 0x07:
            decode_rg8(value, pixels);
            break;
        case 0x02:
            decode_r4g4(value, pixels);
            break;
        case 0x08:
            decode_r5g6b5(value, pixels);
            break;
        case 0x05:
            if (!tex_r16_on_ || (value.format & ~0x3Fu) != 0) {
                throw std::runtime_error("unsupported sampled GX2 texture format " + std::to_string(value.format));
            }
            decode_r16(value, pixels);
            break;
        case 0x19:
        case 0x1A:
            decode_rgba8(value, pixels);
            break;
        case 0x23:
            decode_rgba32f(value, pixels);
            break;
        case 0x0E:
            decode_r32_float(value, pixels);
            break;
        case 0x11:
            decode_r24_unorm_x8(value, pixels);
            break;
        case 0x10:
            decode_r16g16_float(value, pixels);
            break;
        case 0x16:
            decode_r11g11b10_float(value, pixels);
            break;
        case 0x31:
            decode_bc_blocks<8>(value, pixels, bc1_block_rgba);
            break;
        case 0x32:
            decode_bc_blocks<16>(value, pixels, bc2_block_rgba);
            break;
        case 0x33:
            decode_bc3(value, pixels);
            break;
        case 0x34:
            decode_bc4(value, pixels);
            break;
        case 0x35:
            decode_bc5(value, pixels);
            break;
        default:
            throw std::runtime_error(
                "unsupported sampled GX2 texture format " +
                std::to_string(value.format));
        }
        apply_component_map(value.component_map, pixels);
        if (value.image == 0x1EB65000 &&
            NWII_CACHED_GETENV("NWIIU_SHADER_DUMP") != nullptr &&
            dumped_.insert("splash-texture").second) {
            std::ofstream out(
                std::filesystem::path(NWII_CACHED_GETENV("NWIIU_SHADER_DUMP")) /
                    "splash.ppm",
                std::ios::binary);
            out << "P6\n" << value.width << ' ' << value.height << "\n255\n";
            for (size_t i = 0; i < pixels.size(); i += 4) {
                out.write(reinterpret_cast<const char*>(pixels.data() + i), 3);
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
            uint64_t sum_rgb = 0;
            uint64_t sum_a = 0;
            for (size_t i = 0; i < pixels.size(); i += 4) {
                sum_rgb += pixels[i] + pixels[i + 1] + pixels[i + 2];
                sum_a += pixels[i + 3];
            }
            const size_t count = pixels.size() / 4;
            std::fprintf(stderr,
                         "TEXDECODE image=%08X %ux%u fmt=%08X comp=%08X "
                         "mean_rgb=%llu mean_a=%llu\n",
                         value.image, value.width, value.height, value.format,
                         value.component_map,
                         static_cast<unsigned long long>(
                             count ? sum_rgb / (3 * count) : 0),
                         static_cast<unsigned long long>(
                             count ? sum_a / count : 0));
        }
        SDL_Texture* texture = SDL_CreateTexture(
            renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
            static_cast<int>(value.width), static_cast<int>(value.height));
        if (texture == nullptr ||
            !SDL_UpdateTexture(texture, nullptr, pixels.data(),
                               static_cast<int>(value.width * 4)) ||
            !SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR) ||
            !SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND)) {
            SDL_DestroyTexture(texture);
            fail("SDL GX2 texture upload");
        }
        textures_.emplace(key, texture);
        if (snapshot_async()) {
            // this key is re-decoded after a GX2Invalidate, so the
            // guest must copy its image again (see async_record).
            std::lock_guard lock(async_mutex_);
            async_software_keys_.insert(key);
        }
        return texture;
    }

    void trace_shader(const Gx2State& state) {
        if (NWII_CACHED_GETENV("NWIIU_SHADER_TRACE") == nullptr ||
            state.vertex_shader_address == 0 ||
            state.pixel_shader_address == 0 ||
            state.fetch_shader_address == 0) {
            return;
        }
        const auto key = std::tuple{
            state.vertex_shader_address, state.pixel_shader_address,
            state.fetch_shader_address};
        if (shader_traces_.size() >= 256 || !shader_traces_.insert(key).second) {
            return;
        }
        const auto words = [this](uint32_t address, uint32_t count) {
            std::vector<uint32_t> values(count);
            for (uint32_t i = 0; i < count; ++i) {
                values[i] = mem_.read32(address + i * 4, 0);
            }
            return values;
        };
        const auto bytes = [this](uint32_t descriptor, uint32_t size_offset,
                                  uint32_t data_offset) {
            const uint32_t size =
                mem_.read32(descriptor + size_offset, 0);
            const uint32_t data =
                gx2_shader_address(mem_, descriptor, data_offset);
            std::vector<uint8_t> values(size);
            mem_.read_bytes(data, values, 0);
            return values;
        };
        try {
            const auto vs_regs = words(state.vertex_shader_address, 0xD0 / 4);
            const auto ps_regs = words(state.pixel_shader_address, 0xA4 / 4);
            const auto vs =
                bytes(state.vertex_shader_address, 0xD0, 0xD4);
            const auto ps =
                bytes(state.pixel_shader_address, 0xA4, 0xA8);
            const auto fs =
                bytes(state.fetch_shader_address, 0x08, 0x0C);
            const auto translated = translate_latte(
                {vs_regs, vs, ps_regs, ps, fs});
            if (const char* dir = NWII_CACHED_GETENV("NWIIU_SHADER_DUMP");
                dir != nullptr) {
                std::filesystem::create_directories(dir);
                const auto stem =
                    std::filesystem::path(dir) /
                    ("translated_" +
                     std::to_string(state.vertex_shader_address) + "_" +
                     std::to_string(state.pixel_shader_address));
                if (dumped_.insert(stem.string()).second) {
                    std::ofstream(stem.string() + ".vert.glsl")
                        << translated.vertex_glsl;
                    std::ofstream(stem.string() + ".frag.glsl")
                        << translated.fragment_glsl;
                    std::ofstream uniforms(
                        stem.string() + ".uniforms.bin", std::ios::binary);
                    uniforms.write(
                        reinterpret_cast<const char*>(
                            state.uniforms.vertex().data()),
                        static_cast<std::streamsize>(
                            state.uniforms.vertex().size() *
                            sizeof(state.uniforms.vertex()[0])));
                    std::ofstream pixel_uniforms(
                        stem.string() + ".pixel-uniforms.bin",
                        std::ios::binary);
                    pixel_uniforms.write(
                        reinterpret_cast<const char*>(
                            state.uniforms.pixel().data()),
                        static_cast<std::streamsize>(
                            state.uniforms.pixel().size() *
                            sizeof(state.uniforms.pixel()[0])));
                }
            }
            std::fprintf(stderr,
                         "SHADER-OK vs=%08X ps=%08X fs=%08X inputs=%zu "
                         "samplers=%zu\n",
                         state.vertex_shader_address,
                         state.pixel_shader_address,
                         state.fetch_shader_address,
                         translated.vertex_inputs.size(),
                         translated.ps_sampler_slots.size());
            if (dumped_.insert("shader-ok-glsl").second) {
                std::fprintf(stderr, "VERTEX-GLSL\n%sFRAGMENT-GLSL\n%s",
                             translated.vertex_glsl.c_str(),
                             translated.fragment_glsl.c_str());
            }
        } catch (const std::exception& error) {
            std::fprintf(stderr, "SHADER-FAIL vs=%08X ps=%08X fs=%08X %s [vs_size=%X vs_ptr=%08X ps_size=%X ps_ptr=%08X fs_size=%X fs_ptr=%08X]\n",
                         state.vertex_shader_address,
                         state.pixel_shader_address,
                         state.fetch_shader_address, error.what(),
                         mem_.read32(state.vertex_shader_address + 0xD0, 0),
                         gx2_shader_address(mem_, state.vertex_shader_address, 0xD4),
                         mem_.read32(state.pixel_shader_address + 0xA4, 0),
                         gx2_shader_address(mem_, state.pixel_shader_address, 0xA8),
                         mem_.read32(state.fetch_shader_address + 8, 0),
                         mem_.read32(state.fetch_shader_address + 0xC, 0));
        }
    }

    Target& target(uint32_t descriptor) {
        const auto value = color_surface(descriptor);
        if (auto found = targets_.find(target_key(value));
            found != targets_.end()) {
            return found->second;
        }
        SDL_Texture* texture = SDL_CreateTexture(
            renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
            static_cast<int>(value.width), static_cast<int>(value.height));
        if (texture == nullptr ||
            !SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR) ||
            !SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND)) {
            SDL_DestroyTexture(texture);
            fail("SDL GX2 color target");
        }
        return targets_
            .emplace(target_key(value),
                     Target{texture, value.width, value.height})
            .first->second;
    }

    static void append_triangle(std::vector<int>& triangles, uint32_t a,
                                uint32_t b, uint32_t c) {
        triangles.push_back(static_cast<int>(a));
        triangles.push_back(static_cast<int>(b));
        triangles.push_back(static_cast<int>(c));
    }

    std::vector<uint32_t> draw_indices(const Gx2DrawState& draw) {
        std::vector<uint32_t> indices;
        draw_indices_into(draw, indices, mem_);
        return indices;
    }
    // nxdrawalloc NWIIU_NX_RENDER_ARENA=1: the same values into a reused vector.
    void draw_indices_into(const Gx2DrawState& draw, std::vector<uint32_t>& indices, const RenderMemory& m1) {
        rd32census::Scope rd32_scope(rd32census::kIndex);  // nxsnapspan census tag
        indices.assign(draw.count, 0u);
        if (!draw.indexed) {
            for (uint32_t index = 0; index < draw.count; ++index) {
                indices[index] = index + draw.offset;
            }
            return;
        }
        const uint32_t size =
            draw.index_type == 0 || draw.index_type == 4 ? 2u : 4u;
        for (uint32_t index = 0; index < draw.count; ++index) {
            const uint32_t address = draw.indices + index * size;
            if (draw.index_type == 0) {
                indices[index] = m1.read8(address, 0) |
                                 (m1.read8(address + 1, 0) << 8);
            } else if (draw.index_type == 4) {
                indices[index] = m1.read16(address, 0);
            } else if (draw.index_type == 1) {
                indices[index] = m1.read8(address, 0) |
                                 (m1.read8(address + 1, 0) << 8) |
                                 (m1.read8(address + 2, 0) << 16) |
                                 (m1.read8(address + 3, 0) << 24);
            } else {
                indices[index] = m1.read32(address, 0);
            }
            indices[index] += draw.offset;
        }
    }

    static std::vector<int>
    triangle_indices(uint32_t mode, const std::vector<uint32_t>& source) {
        std::vector<int> triangles;
        triangle_indices_into(mode, source, triangles);
        return triangles;
    }
    // nxdrawalloc NWIIU_NX_RENDER_ARENA=1: the same values into a reused vector (cleared first).
    static void triangle_indices_into(uint32_t mode, const std::vector<uint32_t>& source,
                                      std::vector<int>& triangles) {
        triangles.clear();
        if (mode == 4) {
            triangles.reserve(source.size());
            for (uint32_t index : source) {
                triangles.push_back(static_cast<int>(index));
            }
        } else if (mode == 6) {
            for (size_t i = 2; i < source.size(); ++i) {
                if ((i & 1u) == 0) {
                    append_triangle(triangles, source[i - 2], source[i - 1],
                                    source[i]);
                } else {
                    append_triangle(triangles, source[i - 1], source[i - 2],
                                    source[i]);
                }
            }
        } else if (mode == 0x13 || mode == 0x11) {
            // This GX2 rect path supplies four VertexID positions on the
            // native host; triangulate each four-vertex rectangle as a quad.
            for (size_t i = 0; i + 3 < source.size(); i += 4) {
                append_triangle(triangles, source[i], source[i + 1],
                                source[i + 2]);
                append_triangle(triangles, source[i], source[i + 2],
                                source[i + 3]);
            }
        } else if (mode == 5 || mode == 0x14) {
            // triangle fan / quad strip: same expansion as drawprep
            std::vector<uint32_t> expanded;
            drawprep::expand_triangles(mode, source, 0, expanded);
            for (const uint32_t index : expanded) {
                triangles.push_back(static_cast<int>(index));
            }
        } else if (drawprep::line_expandable(mode)) {
            // lines have no triangle form (the 2D software path draws none)
        } else {
            throw std::runtime_error("unsupported GX2 primitive mode " +
                                     std::to_string(mode));
        }
    }

    static bool uses_constant_indexed_rect_shader(
        const LatteTranslation& translated) {
        return translated.vertex_inputs.empty() &&
               translated.vertex_glsl.find(
                   "R[0] = vec4(intBitsToFloat(gl_VertexIndex)") !=
                   std::string::npos &&
               translated.vertex_glsl.find(
                   "c[0 + int(AR.x)].x") != std::string::npos &&
               translated.vertex_glsl.find(
                   "c[4 + int(AR.x)].x") != std::string::npos;
    }

    static std::optional<std::vector<WiiUGpu::RectQuad>>
    expand_constant_rects(const std::vector<uint32_t>& indices,
                          std::span<const uint32_t> uniforms) {
        if (uniforms.size() < 256 * 4 || indices.size() < 3) {
            return std::nullopt;
        }
        std::vector<WiiUGpu::RectQuad> rects;
        rects.reserve(indices.size() / 3);
        const auto read_vector = [uniforms](uint32_t index) {
            std::array<uint32_t, 4> result{};
            std::copy_n(uniforms.begin() + index * 4, 4, result.begin());
            return result;
        };
        const auto generate = [](const auto& a, const auto& b,
                                 const auto& c, char variant) {
            std::array<uint32_t, 4> result{};
            for (size_t lane = 0; lane < result.size(); ++lane) {
                const float av = std::bit_cast<float>(a[lane]);
                const float bv = std::bit_cast<float>(b[lane]);
                const float cv = std::bit_cast<float>(c[lane]);
                float value{};
                if (variant == 'A') {
                    value = bv - (cv - av);
                } else if (variant == 'B') {
                    value = cv - (bv - av);
                } else {
                    value = cv + (bv - av);
                }
                result[lane] = std::bit_cast<uint32_t>(value);
            }
            return result;
        };
        for (size_t offset = 0; offset + 2 < indices.size(); offset += 3) {
            const auto i0 = indices[offset];
            const auto i1 = indices[offset + 1];
            const auto i2 = indices[offset + 2];
            if (std::max({i0, i1, i2}) >= 252) {
                return std::nullopt;
            }
            const std::array<uint32_t, 3> ids{i0, i1, i2};
            std::array<WiiUGpu::RectVertex, 3> input{};
            for (size_t vertex = 0; vertex < input.size(); ++vertex) {
                input[vertex].position = read_vector(ids[vertex]);
                input[vertex].varying = read_vector(ids[vertex] + 4);
            }
            const auto distance_squared = [](const auto& a, const auto& b) {
                const float dx = std::bit_cast<float>(a.position[0]) -
                                 std::bit_cast<float>(b.position[0]);
                const float dy = std::bit_cast<float>(a.position[1]) -
                                 std::bit_cast<float>(b.position[1]);
                return dx * dx + dy * dy;
            };
            const float d01 = distance_squared(input[0], input[1]);
            const float d02 = distance_squared(input[0], input[2]);
            const float d12 = distance_squared(input[1], input[2]);

            WiiUGpu::RectQuad rect{};
            if (d01 > d02 && d01 > d12) {
                rect = {input[2], input[1], input[0],
                        {generate(input[0].position, input[1].position,
                                  input[2].position, 'A'),
                         generate(input[0].varying, input[1].varying,
                                  input[2].varying, 'A')}};
            } else if (d02 > d01 && d02 > d12) {
                rect = {input[1], input[2], input[0],
                        {generate(input[0].position, input[1].position,
                                  input[2].position, 'B'),
                         generate(input[0].varying, input[1].varying,
                                  input[2].varying, 'B')}};
            } else {
                rect = {input[0], input[1], input[2],
                        {generate(input[0].position, input[1].position,
                                  input[2].position, 'C'),
                         generate(input[0].varying, input[1].varying,
                                  input[2].varying, 'C')}};
            }
            rects.push_back(rect);
        }
        return rects;
    }

    // NWIIU_RT_FORMATS=1: host format of a colour surface (RGBA8 when off,
    // for depth / block formats, and for formats we do not model).
    HostFormat host_format_of(const Surface& value) {
        if (!rt_formats_on_) {
            return HostFormat::rgba8;
        }
        // Preserve bitcast integer exports until a matching BC view is bound.
        if (value.format == 0x11F || value.format == 0x122) return HostFormat::rgba32f;
        const auto info = gx2_color_format_info(value.format);
        if (!info || info->block_compressed) {
            return HostFormat::rgba8;
        }
        if (!info->exact) {
            static std::set<uint32_t> logged;
            if (logged.insert(value.format).second) {
                std::fprintf(stderr,
                             "RT-FORMAT unknown GX2 format %X: RGBA8 fallback\n",
                             value.format);
            }
        }
        return info->host;
    }

    // MRT colour targets 1..7 (NWIIU_RT_FORMATS=1): created empty, rendered
    // by the GPU path only.
    WiiUGpu::Texture& gpu_target_unseeded(uint32_t descriptor) {
        const auto value = color_surface(descriptor);
        const auto key = target_key(value);
        if (const auto found = gpu_targets_.find(key);
            found != gpu_targets_.end()) {
            return found->second;
        }
        return gpu_targets_
            .emplace(key, [&] {
                const auto k = rts(value.width, value.height, value.format,
                                   rtscale::Usage::color);
                return gpu_->create_target(value.width, value.height, {},
                                           host_format_of(value), k.up, k.down);
            }())
            .first->second;
    }

    WiiUGpu::Texture& gpu_target(uint32_t descriptor,
                                 SDL_Texture* software_target) {
        const auto value = color_surface(descriptor);
        const auto key = target_key(value);
        if (const auto found = gpu_targets_.find(key);
            found != gpu_targets_.end()) {
            return found->second;
        }
        std::vector<uint8_t> pixels(static_cast<size_t>(value.width) *
                                    value.height * 4);
        if (!SDL_SetRenderTarget(renderer_, software_target)) {
            fail("SDL_SetRenderTarget");
        }
        SDL_Surface* snapshot = SDL_RenderReadPixels(renderer_, nullptr);
        if (snapshot == nullptr) {
            fail("SDL_RenderReadPixels");
        }
        SDL_Surface* rgba =
            SDL_ConvertSurface(snapshot, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(snapshot);
        if (rgba == nullptr) {
            fail("SDL_ConvertSurface");
        }
        if (rgba->w != static_cast<int>(value.width) ||
            rgba->h != static_cast<int>(value.height)) {
            SDL_DestroySurface(rgba);
            throw std::runtime_error("SDL GPU seed dimensions");
        }
        for (uint32_t row = 0; row < value.height; ++row) {
            std::memcpy(pixels.data() + static_cast<size_t>(row) *
                                            value.width * 4,
                        static_cast<const uint8_t*>(rgba->pixels) +
                            static_cast<size_t>(row) * rgba->pitch,
                        static_cast<size_t>(value.width) * 4);
        }
        SDL_DestroySurface(rgba);
        return gpu_targets_
            .emplace(key, [&] {
                const auto k = rts(value.width, value.height, value.format,
                                   rtscale::Usage::color);
                return gpu_->create_target(value.width, value.height, pixels,
                                           host_format_of(value), k.up, k.down);
            }())
            .first->second;
    }

    // Native movie: the tag the H.264 HLE left at the start of a plane image,
    // if any (reads 8 bytes through mem_, so it works on the async snapshot).
    std::optional<native_movie::Tag> movie_tag(const Surface& value) {
        if (!native_movie::enabled() || !native_movie::store().active() ||
            value.image == 0) {
            return std::nullopt;
        }
        std::array<uint8_t, native_movie::kTagSize> bytes{};
        try {
            mem_.read_bytes(value.image, bytes, 0);
        } catch (const std::exception&) {
            return std::nullopt;
        }
        const auto tag = native_movie::decode_tag(bytes);
        if (tag.has_value()) {
            movie_tag_seen_ = true;
        }
        return tag;
    }

    // Substitute tier: texture bytes from the host frame named by the tag.
    // Returns true when `pixels` was produced (or the frame is gone: then
    // `pixels` is left empty and the caller keeps its previous upload).
    void trace_movie_upload(const Surface& value, const native_movie::Tag& tag) {
        if (tag.plane != 0 ||
            NWII_CACHED_GETENV("NWIIU_MOVIE_UPLOAD_TRACE") == nullptr) {
            return;
        }
        const auto frame = native_movie::store().find(tag.serial);
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        std::fprintf(stderr,
                     "MOVIE-UPLOAD wall_ms=%llu swap=%llu image=%08X "
                     "serial=%u pts_ms=%.3f available=%u\n",
                     static_cast<unsigned long long>(now),
                     static_cast<unsigned long long>(swap_count_), value.image,
                     tag.serial, frame ? frame->timestamp : -1.0, frame ? 1u : 0u);
    }

    bool movie_pixels(const Surface& value, std::vector<uint8_t>& pixels) {
        const auto tag = movie_tag(value);
        if (!tag.has_value()) {
            return false;
        }
        const uint32_t format = value.format & 0x3Fu;
        if (format != (tag->plane == 0 ? 0x01u : 0x07u)) {
            return false;
        }
        const auto frame = native_movie::store().find(tag->serial);
        if (frame == nullptr) {
            flightrec::rec(flightrec::EvMovie, tag->serial, 5, swap_count_);
            pixels.clear();
            return true;
        }
        const uint32_t width = tag->plane == 0 ? frame->width : frame->width / 2;
        const uint32_t height =
            tag->plane == 0 ? frame->height : frame->height / 2;
        if (value.width != width || value.height != height) {
            return false;
        }
        native_movie::expand_plane(tag->plane == 0 ? frame->luma()
                                                   : frame->chroma(),
                                   frame->pitch, width, height,
                                   tag->plane == 0 ? 1 : 2, pixels);
        native_movie::store().note_identified(tag->serial);
        flightrec::rec(flightrec::EvMovie, tag->serial, 3, swap_count_);
        apply_component_map(value.component_map, pixels);
        return true;
    }

    // pmsblock NWIIU_TEX_RAW_DUMP=<image hex>[,<hex>..]: once per image, write
    // the guest bytes (<= 1 MiB), our decoded RGBA8 (before the component map)
    // and the surface fields + block offsets (legacy and addrlib tiling) to
    // NWIIU_TEX_RAW_DUMP_DIR (default "."). Diagnostic only.
    static bool tex_raw_listed(const char* list, uint32_t image) {
        for (const char* p = list; *p;) {
            const char* e = std::strchr(p, ',');
            const size_t n = e ? size_t(e - p) : std::strlen(p);
            if (std::strtoul(std::string(p, n).c_str(), nullptr, 16) == image) return true;
            p += n + (e ? 1 : 0);
        }
        return false;
    }
    void tex_raw_dump(const Surface& value, const std::vector<uint8_t>& pixels) {
        const char* list = NWII_CACHED_GETENV("NWIIU_TEX_RAW_DUMP");
        if (list == nullptr) return;
        char want[16];
        std::snprintf(want, sizeof(want), "%X", value.image);
        const bool hit = tex_raw_listed(list, value.image);
        static std::set<uint32_t> done;
        if (!hit || !done.insert(value.image).second) return;
        const char* d = NWII_CACHED_GETENV("NWIIU_TEX_RAW_DUMP_DIR");
        const std::filesystem::path dir = d ? d : ".";
        std::filesystem::create_directories(dir);
        const std::string base = (dir / ("texraw_" + std::string(want))).string();
        std::vector<uint8_t> raw(std::min<uint32_t>(value.image_size, 1u << 20));
        mem_.read_bytes(value.image, raw, 0);
        std::ofstream(base + ".bin", std::ios::binary)
            .write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
        std::ofstream(base + ".rgba", std::ios::binary)
            .write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
        std::ofstream txt(base + ".txt");
        txt << std::hex << "image=" << value.image << " size=" << value.image_size
            << " fmt=" << value.format << std::dec << " w=" << value.width << " h=" << value.height
            << " mode=" << value.mode << " swizzle=" << std::hex
            << value.swizzle << std::dec << " pitch=" << value.pitch << " comp=" << std::hex
            << value.component_map << std::dec << " legacy=" << latte::tile_legacy() << "\n";
        const uint32_t hw = value.format & 0x3Fu;
        const bool bc = hw >= 0x31 && hw <= 0x35;
        const uint32_t bpe = !bc ? 4u : (hw == 0x31 || hw == 0x34) ? 8u : 16u;
        const uint32_t bw = bc ? (value.width + 3) / 4 : value.width;
        const uint32_t bh = bc ? (value.height + 3) / 4 : value.height;
        for (uint32_t by = 0; by < std::min(bh, 64u); ++by) {
            for (uint32_t bx = 0; bx < std::min(bw, 16u); ++bx) {
                txt << "blk " << bx << "," << by << " off=" << tiled_offset(bx, by, value.pitch, value.mode, value.swizzle, bpe)
                    << " legacy=" << latte::legacy_renderer_offset(bx, by, value.pitch, value.mode, value.swizzle, bpe)
                    << " addrlib=" << latte::tiled_offset(bx, by, value.pitch, value.mode, value.swizzle, bpe) << "\n";
            }
        }
        std::fprintf(stderr, "TEX-RAW-DUMP image=%08X %ux%u fmt=%X mode=%u pitch=%u size=%u -> %s.*\n",
                     value.image, value.width, value.height, value.format, value.mode, value.pitch,
                     value.image_size, base.c_str());
    }

    // csplazapre NWIIU_TEX_PRELOAD (runtime/tex_preload.h).
    struct TexPreloadJob {
        TextureKey key;
        Surface value;
        uint32_t descriptor{};
        uint64_t sig{};
        bool ok{};
        std::vector<uint8_t> pixels;
        uint64_t hash{};       // texpre-fix: full hash of the raw snapshot
        uint64_t raw_bytes{};  // snapshot size (queued-bytes accounting)
        uint32_t mips{};       // descriptor mip count at scan time
    };
    struct TexPreloadAdopted {
        uint64_t bytes{};
        uint64_t hash{};
        uint64_t swap{};  // push18: swap_count_ at adoption (age-out)
    };
    // Worker thread: decode `value` from a snapshot of its image bytes.
    bool decode_snapshot(const Surface& value, const std::vector<uint8_t>& raw,
                         std::vector<uint8_t>& pixels) const {
        pixels.assign(static_cast<size_t>(value.width) * value.height * 4, 0);
        struct Use {
            Use(uint32_t base, uint32_t size, const uint8_t* data) {
                decode_src() = {base, size, data, 0, 0xFFFFFFFFu};
            }
            ~Use() { decode_src() = {}; }
        } use(value.image, static_cast<uint32_t>(raw.size()), raw.data());
        try {
            decode_format(value, pixels);
        } catch (const std::exception&) {
            return false;
        }
        apply_component_map(comp_replicate_on()
                                ? comp_map_replicate(value.format & 0x3Fu,
                                                     value.component_map,
                                                     comp_replicate_mask())
                                : value.component_map,
                            pixels, snorm_bc5(value) ? 127 : 255);
        return true;
    }
    // Draw path, texture not in the cache: was it announced by an init?
    // hitches: journal next to the pipeline journal unless a list is named.
    texpreload::UseList& tex_preload_list() {
        static texpreload::UseList list{[] {
            std::string dir;
            if (auto* cache = shcache::ShaderCache::instance(); cache != nullptr) {
                dir = cache->disk().dir().string();
            }
            return texpreload::choose_list(NWII_CACHED_GETENV("NWIIU_TEX_PRELOAD_LIST"), dir);
        }()};
        static const bool logged = [] {
            const auto& l = list;
            std::fprintf(stderr, "TEX-PRELOAD-LIST mode=%s keys=%zu stale_dropped=%d path=%s\n",
                         l.mode() == texpreload::ListMode::journal ? "journal"
                         : l.mode() == texpreload::ListMode::all  ? "all"
                                                                   : "none",
                         l.size(), l.stale_dropped() ? 1 : 0, l.path().c_str());
            return true;
        }();
        static_cast<void>(logged);
        return list;
    }
    uint64_t tex_content_key(const Surface& v, uint64_t sig) const {
        return texpreload::content_key(sig, v.width, v.height, v.format, v.image_size, v.mode,
                                       v.swizzle, v.pitch, v.component_map);
    }
    static uint64_t tex_shape_key(const Surface& v) {
        return texpreload::shape_key(v.width, v.height, v.format, v.image_size, v.mode, v.swizzle,
                                     v.pitch, v.component_map);
    }
    void tex_preload_first_use(const TextureKey& key, const Surface& value) {
        if (tex_preload_list().enabled() && !snapshot_async()) {
            tex_preload_list().add(tex_content_key(value, content_signature(mem_, value)),
                                   tex_shape_key(value));
        }
        if (const auto it = tex_preload_seen_.find(key); it != tex_preload_seen_.end()) {
            ++tex_preload_stats_.miss_announced;
            ++tex_preload_stats_.lead[texpreload::lead_bucket(swap_count_ - it->second)];
            tex_preload_seen_.erase(it);
        } else {
            ++tex_preload_stats_.miss_unknown;
        }
    }
    void tex_preload_swap() {
        const int mode = texpreload::mode();
        // texpre-fix: the per-swap budget starts before the journal append, so
        // that append counts in scan_ms and eats into the budget.
        const auto t_scan0 = std::chrono::steady_clock::now();
        texpreload::TimeBudget swap_budget(texpreload::budget_ns(), texpreload::steady_ns);
        texpreload::TimeBudget scan_budget(texpreload::budget_ns() / 2, texpreload::steady_ns);
        tex_preload_list().flush();  // hitches: last frame's new first uses, one append
        // plazacombo: the live render thread (NWIIU_RENDER_THREAD) owns the
        // texture cache and reads guest memory like sync mode, so only the
        // snapshot ring (NWIIU_ASYNC_RENDER) skips the preload.
        if (snapshot_async() || gpu_ == nullptr) return;
        // texpre: per-swap time budget; the scan gets half, the checks + uploads the rest
        const uint64_t queue_cap = texpreload::queue_cap_bytes(texpreload::budget_bytes());
        const uint64_t unused_cap = texpreload::unused_cap_bytes(texpreload::budget_bytes());
        // bytes held: raw snapshots in flight + decoded results waiting
        uint64_t held = tex_preload_queued_raw_;
        for (const auto& j : tex_preload_ready_) held += j.pixels.size();
        const std::vector<uint32_t> announced = texpreload::feed().drain();
        const auto scan_one = [&](uint32_t d) {
            ++tex_preload_stats_.inits;
            texpreload::SurfaceDesc sd;
            Surface value;
            uint32_t mips = 0;
            try {
                value = surface(d);  // GX2Surface: imageSize 0x20, image 0x24
                sd = {mem_.read32(d + 0x00, 0), value.width, value.height,
                      mem_.read32(d + 0x0C, 0), mem_.read32(d + 0x18, 0), mem_.read32(d + 0x1C, 0),
                      value.format, value.image, value.image_size};
                mips = mem_.read32(d + 0x10, 0);
            } catch (const std::exception&) {
                ++tex_preload_stats_.ineligible;
                return;
            }
            if (!texpreload::eligible(sd) ||
                (texpreload::is_bc(value.format) && tex_bc_native_mode() != 0)) {
                if (++tex_preload_stats_.ineligible <= 12 && mode == 2) {
                    std::fprintf(stderr,
                                 "TEX-PRELOAD-SKIP tex=%08X dim=%u %ux%u depth=%u aa=%u use=%X "
                                 "fmt=%X image=%08X size=%u\n",
                                 d, sd.dim, sd.width, sd.height, sd.depth, sd.aa, sd.use,
                                 sd.format, sd.image, sd.image_size);
                }
                return;
            }
            const auto key = texture_key(value);
            if (gpu_textures_.count(key) != 0 || tex_preload_seen_.count(key) != 0) {
                ++tex_preload_stats_.known;
                return;
            }
            if (mode == 2) {  // trace: remember the announcement only
                tex_preload_seen_.emplace(key, swap_count_);
                return;
            }
            if (movie_tag(value)) {
                ++tex_preload_stats_.ineligible;
                return;
            }
            if (tex_preload_list().mode() == texpreload::ListMode::none) {
                ++tex_preload_stats_.unlisted;  // no list: nothing to preload
                return;
            }
            uint64_t sig = 0;
            uint64_t unlisted_id = 0;
            std::vector<uint8_t> raw;
            try {
                // texpre: no content signature (a guest-memory read) for a
                // texture that cannot be listed (shape) or failed lately.
                if (texpreload::prefilter_on() && tex_preload_list().mode() == texpreload::ListMode::journal) {
                    const uint64_t shape = tex_shape_key(value);
                    unlisted_id = texpreload::UnlistedCache::id(value.image, shape);
                    if (!tex_preload_list().shape_may_match(shape) ||
                        tex_preload_unlisted_.recent(unlisted_id, swap_count_)) {
                        ++tex_preload_stats_.prefiltered;
                        return;
                    }
                }
                sig = content_signature(mem_, value);
                if (!tex_preload_list().preload(tex_content_key(value, sig))) {
                    ++tex_preload_stats_.unlisted;
                    if (unlisted_id != 0) tex_preload_unlisted_.note(unlisted_id, swap_count_);
                    return;
                }
                // texpre-fix: memory caps. Past a cap the texture simply keeps
                // the first-use decode (it is not marked as announced).
                if (!texpreload::within_cap(held, texpreload::job_cost(value.image_size, value.width, value.height), queue_cap) ||
                    tex_preload_adopted_bytes_ > unused_cap) {
                    ++tex_preload_stats_.capped;
                    return;
                }
                raw.resize(value.image_size);
                mem_.read_bytes(value.image, raw, 0);
            } catch (const std::exception&) {
                ++tex_preload_stats_.ineligible;
                return;
            }
            tex_preload_seen_.emplace(key, swap_count_);
            ++tex_preload_stats_.queued;
            const uint64_t cost = texpreload::job_cost(raw.size(), value.width, value.height);
            held += cost;
            tex_preload_queued_raw_ += cost;
            if (!tex_preload_pool_) {
                tex_preload_pool_ = std::make_unique<texpreload::Pool<TexPreloadJob>>(
                    texpreload::parse_threads(NWII_CACHED_GETENV("NWIIU_TEX_PRELOAD_THREADS")));
            }
            tex_preload_pool_->submit(
                [this, key, value, d, sig, mips, cost, raw = std::move(raw)]() {
                    TexPreloadJob job{key, value, d, sig, false, {}};
                    job.mips = mips;
                    job.raw_bytes = cost;
                    job.hash = texpreload::full_hash(raw.data(), raw.size());
                    job.ok = decode_snapshot(value, raw, job.pixels);
                    return job;
                });
        };
        const auto scanned = texpreload::scan_budgeted(
            announced, scan_budget, scan_one,
            [](const uint32_t* first, const uint32_t* last) {
                texpreload::feed().requeue_front(first, last);
            });
        if (scanned.deferred) ++tex_preload_stats_.deferred_scans;
        const auto t_scan1 = std::chrono::steady_clock::now();
        if (tex_preload_pool_) {
            for (auto& job : tex_preload_pool_->take_ready()) {
                tex_preload_queued_raw_ -= std::min(tex_preload_queued_raw_, job.raw_bytes);
                tex_preload_ready_.push_back(std::move(job));
            }
        }
        const auto tally = texpreload::adopt_budgeted(
            tex_preload_ready_, texpreload::budget_bytes(), swap_budget,
            [](const TexPreloadJob& j) { return static_cast<uint64_t>(j.pixels.size()); },
            // late: the draw won (key no longer announced) or the cache has it
            [&](const TexPreloadJob& j) {
                if (tex_preload_seen_.count(j.key) == 0) return true;
                if (gpu_textures_.count(j.key) != 0) {
                    tex_preload_seen_.erase(j.key);
                    return true;
                }
                return false;
            },
            [&](const TexPreloadJob& job) {
                tex_preload_seen_.erase(job.key);
                if (!job.ok) return texpreload::Verdict::failed;
                try {
                    if (texture_key(surface(job.descriptor)) != job.key) {
                        return texpreload::Verdict::moved;
                    }
                    if (content_signature(mem_, job.value) != job.sig) {
                        return texpreload::Verdict::stale;
                    }
                    if (mem_.read32(job.descriptor + 0x10, 0) != job.mips) {
                        return texpreload::Verdict::mips;
                    }
                } catch (const std::exception&) {
                    return texpreload::Verdict::moved;
                }
                return texpreload::Verdict::adopt;
            },
            [&](const TexPreloadJob& job) {
                create_static_texture(job.key, job.value, job.descriptor, job.pixels);
                tex_preload_adopted_[job.key] = {job.pixels.size(), job.hash, swap_count_};
                tex_preload_adopted_bytes_ += job.pixels.size();
            });
        tex_preload_stats_.late += tally.late;
        tex_preload_stats_.failed += tally.failed;
        tex_preload_stats_.moved += tally.moved;
        tex_preload_stats_.stale += tally.stale;
        tex_preload_stats_.mips += tally.mips;
        tex_preload_stats_.adopted += tally.adopted;
        tex_preload_stats_.adopted_bytes += tally.adopted_bytes;
        tex_preload_sweep();
        if (tally.deferred) ++tex_preload_stats_.deferred_adopts;
        {
            // texpre: what the swap-time work costs (scan = journal append + announcements, adopt = checks + uploads)
            const auto t_end = std::chrono::steady_clock::now();
            const uint64_t scan = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t_scan1 - t_scan0).count());
            const uint64_t adopt = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t_end - t_scan1).count());
            tex_preload_stats_.ns_scan += scan;
            tex_preload_stats_.ns_adopt += adopt;
            if (scan + adopt > 500000) {
                ++tex_preload_stats_.slow_swaps;
                if (mode == 1 && NWII_CACHED_GETENV("NWIIU_TEX_PRELOAD_SLOWLOG") != nullptr) {
                    std::fprintf(stderr, "TEX-PRELOAD-SLOW swap=%llu scan_ms=%.2f adopt_ms=%.2f adopted=%llu\n",
                                 static_cast<unsigned long long>(swap_count_), scan / 1e6, adopt / 1e6,
                                 static_cast<unsigned long long>(tally.adopted));
                }
            }
        }
        // the timing fields change every swap: print only when a count moved
        if (swap_count_ % 60 == 0 && !tex_preload_stats_.same_counts(tex_preload_logged_)) {
            tex_preload_logged_ = tex_preload_stats_;
            framelog::print("%s\n",
                            tex_preload_stats_
                                .line(swap_count_, tex_preload_pool_ ? tex_preload_pool_->pending() : 0,
                                      tex_preload_adopted_.size(), tex_preload_list().size(),
                                      tex_preload_list().failed_flushes())
                                .c_str());
        }
    }

    // First draw of an adopted texture: is the guest memory still what the
    // preload decoded? The content signature samples <= 4096 words, so compare
    // a full hash of the live bytes with the hash of the snapshot. On a
    // mismatch the adopted texture is dropped and the caller decodes the
    // normal way. Returns true when the adopted texture may be used.
    // Frees an adopted texture exactly like the stale path (never just forgets
    // it: a kept GPU texture would skip the first-draw full-hash check).
    void tex_preload_release(const TextureKey& key) {
        if (const auto found = gpu_textures_.find(key); found != gpu_textures_.end()) {
            gpu_->release(found->second);
            gpu_textures_.erase(found);
        }
        guest_mips_.erase(key);
        gpu_texture_sigs_.erase(key);
    }
    // nxm4 NWIIU_TEX_BUDGET_MB: release the least recently used decoded textures beyond the byte budget
    // (they are re-decoded from guest memory on the next use, like any miss). Every 30 swaps.
    void tex_budget_sweep() {
        static const uint64_t budget = texbudget::budget_bytes_from_env();
        static const uint64_t min_age = [] {
            const char* v = std::getenv("NWIIU_TEX_BUDGET_AGE");
            return v != nullptr && v[0] != '\0' ? std::strtoull(v, nullptr, 10) : uint64_t{120};
        }();
        // nxmembudget NWIIU_MEMBUDGET: publish the decoded-texture bytes every 30 swaps and serve the governor's
        // trim request at the next swap (render thread; releases go through the GPU's deferred release, so a
        // texture a submit in flight still reads is freed after its fence).
        if (membudget::env_mode() != membudget::Mode::off) membudget_sweep();
        if (budget == 0 || swap_count_ % 30 != 0) return;
        std::vector<texbudget::Entry> entries;
        std::vector<TextureKey> keys;
        entries.reserve(gpu_textures_.size());
        keys.reserve(gpu_textures_.size());
        for (const auto& [key, tex] : gpu_textures_) {
            const auto used = gpu_texture_used_.find(key);
            const uint64_t scale = tex.scale ? tex.scale : 1u;
            uint64_t bytes = uint64_t{tex.width} * tex.height * scale * scale * WiiUGpu::texel_bytes(tex.format);
            if (tex.levels > 1) bytes += bytes / 3;
            entries.push_back({used != gpu_texture_used_.end() ? used->second : 0, bytes, keys.size()});
            keys.push_back(key);
        }
        const auto victims = texbudget::pick_victims(std::move(entries), budget, swap_count_, min_age);
        for (const uint64_t id : victims) {
            tex_preload_release(keys[id]);
            gpu_texture_used_.erase(keys[id]);
            ++tex_budget_evicted_;
        }
    }
    uint64_t gpu_texture_bytes(const WiiUGpu::Texture& tex) const {
        const uint64_t scale = tex.scale ? tex.scale : 1u;
        uint64_t bytes = uint64_t{tex.width} * tex.height * scale * scale * WiiUGpu::texel_bytes(tex.format);
        if (tex.levels > 1) bytes += bytes / 3;
        return bytes;
    }
    void membudget_sweep() {
        auto& req = membudget::textures();
        if (!req.pending() && swap_count_ % 30 != 0) return;
        uint64_t total = 0;
        for (const auto& [key, tex] : gpu_textures_) total += gpu_texture_bytes(tex);
        uint64_t want = 0;
        membudget::Level level = membudget::Level::ok;
        if (req.take(want, level)) {
            std::vector<membudget::Candidate> cands;
            std::vector<TextureKey> keys;
            cands.reserve(gpu_textures_.size());
            keys.reserve(gpu_textures_.size());
            for (const auto& [key, tex] : gpu_textures_) {
                const auto used = gpu_texture_used_.find(key);
                // textures sampled this swap or last are excluded by min_age (>= 2); fences are the GPU's job
                cands.push_back({keys.size(), gpu_texture_bytes(tex),
                                 used != gpu_texture_used_.end() ? used->second : 0, 0, false});
                keys.push_back(key);
            }
            const auto victims =
                membudget::pick_lru(std::move(cands), want, swap_count_, membudget::min_age_for(level, 120), 0);
            uint64_t released = 0;
            for (const uint64_t id : victims) {
                if (const auto f = gpu_textures_.find(keys[id]); f != gpu_textures_.end())
                    released += gpu_texture_bytes(f->second);
                tex_preload_release(keys[id]);
                gpu_texture_used_.erase(keys[id]);
                ++tex_budget_evicted_;
            }
            req.report_released(released);
            total -= std::min(total, released);
        }
        req.publish_bytes(total);
    }
    void tex_preload_sweep() {
        if (tex_preload_adopted_.empty() || swap_count_ % texpreload::kAdoptedSweepEvery != 0) return;
        static const uint64_t max_age = texpreload::parse_adopted_age(NWII_CACHED_GETENV("NWIIU_TEX_PRELOAD_AGE"));
        tex_preload_stats_.aged += texpreload::age_out_adopted(
            tex_preload_adopted_, swap_count_, max_age,
            [this](const TextureKey& k, const TexPreloadAdopted& a) {
                tex_preload_release(k);
                tex_preload_adopted_bytes_ -= std::min(tex_preload_adopted_bytes_, a.bytes);
            });
    }
    bool tex_preload_verify(const TextureKey& key, const Surface& value, const TexPreloadAdopted& adopted) {
        std::vector<uint8_t>& live = tex_preload_verify_buf_;
        try {
            live.resize(value.image_size);
            mem_.read_bytes(value.image, live, 0);
        } catch (const std::exception&) {
            return true;  // unreadable: nothing better to compare
        }
        if (texpreload::full_hash(live.data(), live.size()) == adopted.hash) return true;
        ++tex_preload_stats_.stale_full;
        tex_preload_release(key);
        return false;
    }

    // The CPU decode of one sampled surface into RGBA8 (level 0), by format.
    // Reads only through src8 (+ members fixed at start): with decode_src()
    // set to a snapshot it is safe on any thread (csplazapre).
    void decode_format(const Surface& value, std::vector<uint8_t>& pixels) const {
        switch (value.format & 0x3Fu) {
        case 0x01: decode_r8(value, pixels); break;
        case 0x07: decode_rg8(value, pixels); break;
        case 0x02: decode_r4g4(value, pixels); break;
        case 0x08: decode_r5g6b5(value, pixels); break;
        case 0x05:
            if (!tex_r16_on_ || (value.format & ~0x3Fu) != 0) {
                throw std::runtime_error("unsupported sampled GX2 texture format " + std::to_string(value.format));
            }
            decode_r16(value, pixels);
            break;
        case 0x19:
        case 0x1A: decode_rgba8(value, pixels); break;
        case 0x23: decode_rgba32f(value, pixels); break;
        case 0x0E: decode_r32_float(value, pixels); break;
        case 0x11: decode_r24_unorm_x8(value, pixels); break;
        case 0x10: decode_r16g16_float(value, pixels); break;
        case 0x16: decode_r11g11b10_float(value, pixels); break;
        case 0x31: decode_bc_blocks<8>(value, pixels, bc1_block_rgba); break;
        case 0x32: decode_bc_blocks<16>(value, pixels, bc2_block_rgba); break;
        case 0x33: decode_bc3(value, pixels); break;
        case 0x34: decode_bc4(value, pixels); break;
        case 0x35: decode_bc5(value, pixels); break;
        default:
            throw std::runtime_error(
                "unsupported sampled GX2 texture format " +
                std::to_string(value.format));
        }
    }

    std::vector<uint8_t> decoded_pixels(const Surface& value) {
        rd32census::Scope rd32_scope(rd32census::kTexData);  // nxsnapspan census tag
        if (!valid_gx2_texture_extent(value.width, value.height))
            throw std::invalid_argument("invalid GX2 decode dimensions");
        framecost::Scope dec_cost(framecost::TexDecode);
        std::vector<uint8_t> pixels(
            static_cast<size_t>(value.width) * value.height * 4);
        if (movie_pixels(value, pixels)) {
            return pixels;
        }
        const auto decode = [&] { decode_format(value, pixels); };
        const uint32_t hw_format = value.format & 0x3Fu;
        const bool bc = hw_format >= 0x31 && hw_format <= 0x35;
        if (tex_fast_decode_on() &&
            (bc || hw_format == 0x1A || hw_format == 0x19 || hw_format == 0x01) &&
            value.image_size != 0 && value.image_size <= (64u << 20)) {
            std::vector<uint8_t> bulk(value.image_size);
            mem_.read_bytes(value.image, bulk, 0);
            struct Use {
                Use(uint32_t base, uint32_t size, const uint8_t* data, uint32_t lo, uint32_t hi) {
                    decode_src() = {base, size, data, lo, hi};
                }
                ~Use() { decode_src() = {}; }
            };
            const uint32_t bands = bc ? bcn_decode_bands(value.width, value.height) : 1u;
            if (bands <= 1) {
                Use use(value.image, value.image_size, bulk.data(), 0, 0xFFFFFFFFu);
                decode();
            } else {
                std::vector<std::thread> workers;
                std::vector<std::exception_ptr> errors(bands);
                for (uint32_t t = 1; t < bands; ++t) {
                    workers.emplace_back([&, t] {
                        ::nwii::runtime::threadrole::apply(::nwii::runtime::threadrole::Role::worker);
                        const auto [lo, hi] = bcn_band(t, bands, value.height);
                        Use use(value.image, value.image_size, bulk.data(), lo, hi);
                        try {
                            decode();
                        } catch (...) {
                            errors[t] = std::current_exception();
                        }
                        ::nwii::runtime::thrcensus::beat(true);
                    });
                }
                {
                    const auto [lo, hi] = bcn_band(0, bands, value.height);
                    Use use(value.image, value.image_size, bulk.data(), lo, hi);
                    try {
                        decode();
                    } catch (...) {
                        errors[0] = std::current_exception();
                    }
                }
                for (auto& w : workers) w.join();
                for (const auto& e : errors)
                    if (e) std::rethrow_exception(e);
            }
            // NWIIU_TEX_FAST_DECODE_VERIFY=1: decode again on the slow path
            // (per-byte guest reads, one thread) and count differing bytes.
            if (NWII_CACHED_GETENV("NWIIU_TEX_FAST_DECODE_VERIFY") != nullptr) {
                std::vector<uint8_t> fast = pixels;
                std::fill(pixels.begin(), pixels.end(), uint8_t{0});
                decode();
                const uint64_t diff = count_byte_diffs(fast, pixels);
                static uint64_t checked = 0, bad = 0, bytes = 0;
                ++checked;
                bad += diff != 0;
                bytes += diff;
                if (diff != 0 || (checked & (checked - 1)) == 0) {
                    std::fprintf(stderr,
                                 "TEX-FAST-VERIFY checked=%llu mismatched=%llu bytes=%llu "
                                 "last fmt=0x%x %ux%u bands=%u diff=%llu\n",
                                 static_cast<unsigned long long>(checked),
                                 static_cast<unsigned long long>(bad),
                                 static_cast<unsigned long long>(bytes),
                                 value.format, value.width, value.height, bands,
                                 static_cast<unsigned long long>(diff));
                }
            }
        } else {
            decode();
        }
        tex_raw_dump(value, pixels);
        apply_component_map(comp_replicate_on()
                                ? comp_map_replicate(value.format & 0x3Fu,
                                                     value.component_map,
                                                     comp_replicate_mask())
                                : value.component_map,
                            pixels, snorm_bc5(value) ? 127 : 255);
        return pixels;
    }

    // tphd-perf NWIIU_RT_SNAPSHOT_GPU=1: the legacy CPU snapshot (download
    // with a wait for GPU idle, then upload) of `source` into the snapshot
    // texture of `key`, done as a GPU copy recorded at the same point of the
    // command stream when that is byte-identical (rt_snapshot_gpu_exact).
    // nullopt = take the CPU path (also under NWIIU_GPU_SOURCE_TRACE, which
    // prints downloaded pixels).
    std::optional<WiiUGpu::Texture> rt_snapshot_gpu(const TargetKey& key,
                                                    const WiiUGpu::Texture& source) {
        if (!rt_snapshot_gpu_on_ ||
            NWII_CACHED_GETENV("NWIIU_GPU_SOURCE_TRACE") != nullptr) {
            return std::nullopt;
        }
        const RtSnapshotShape target{source.format == HostFormat::rgba8,
                                     source.width, source.height,
                                     // NWIIU_RT_SCALE: a downscaled target is "scaled": CPU path
                                     static_cast<uint32_t>(source.scale * source.down), source.levels};
        auto snapshot = gpu_sample_copies_.find(key);
        std::optional<RtSnapshotShape> existing;
        if (snapshot != gpu_sample_copies_.end()) {
            const auto& t = snapshot->second;
            existing = RtSnapshotShape{t.format == HostFormat::rgba8, t.width,
                                       t.height, static_cast<uint32_t>(t.scale * t.down), t.levels};
        }
        if (!rt_snapshot_gpu_exact(true, target,
                                   existing ? &*existing : nullptr)) {
            if (++rt_snapshot_cpu_copies_ <= 4) {
                std::fprintf(stderr,
                             "RT-SNAPSHOT-GPU CPU snapshot kept: target %ux%u format=%u "
                             "scale=%u snapshot=%s (NWIIU_RT_SNAPSHOT_GPU=1)\n",
                             source.width, source.height,
                             static_cast<unsigned>(source.format), source.scale,
                             existing ? "other shape" : "none");
            }
            return std::nullopt;
        }
        if (snapshot == gpu_sample_copies_.end()) {
            snapshot = gpu_sample_copies_
                           .emplace(key, gpu_->create_texture(source.width,
                                                              source.height, {}))
                           .first;
        }
        gpu_->copy(source, snapshot->second, stream::CopyWhy::rt_snapshot);
        last_sample_src_ = TexSource::rt_gpucopy;
        if (++rt_snapshot_gpu_copies_ == 1) {
            std::fprintf(stderr, "RT-SNAPSHOT-GPU first GPU copy %ux%u (NWIIU_RT_SNAPSHOT_GPU=1)\n",
                         source.width, source.height);
        }
        return snapshot->second;
    }

    // Samples a live GPU render target without leaving the GPU
    // (NWIIU_RT_DIRECT_SAMPLE=1): the target itself is bound, or a GPU copy
    // of it when it is also the colour output of this draw. Returns a null
    // texture when the legacy CPU snapshot must be used.
    WiiUGpu::Texture gpu_direct_target_sample(
        const TargetKey& sampled_key, const TargetKey& live_key,
        WiiUGpu::Texture live, const TargetKey* output_key,
        const Surface& value) {
        const RtSamplePath sample_path =
            mrt_active_on_
                ? rt_sample_path(rt_direct_sample_, live_key,
                                 std::span<const Gx2RtKey>(sample_outputs_))
                : rt_sample_path(rt_direct_sample_, live_key, output_key);
        last_sample_src_ = sample_path == RtSamplePath::bind_target
                               ? TexSource::rt_bind
                           : sample_path == RtSamplePath::gpu_snapshot
                               ? TexSource::rt_gpucopy
                               : TexSource::rt_cpucopy;
        switch (sample_path) {
        case RtSamplePath::cpu_snapshot:
            flightrec::rec_verbose(flightrec::EvTexture, value.image,
                                   uint64_t{live.width} << 32 | live.height,
                                   value.format, 5);
            return {};
        case RtSamplePath::bind_target:
            flightrec::rec_verbose(flightrec::EvTexture, value.image,
                                   uint64_t{live.width} << 32 | live.height,
                                   value.format, 3);
            return live;
        case RtSamplePath::gpu_snapshot: break;
        }
        flightrec::rec_verbose(flightrec::EvTexture, value.image,
                               uint64_t{live.width} << 32 | live.height,
                               value.format, 4);
        auto snapshot = gpu_sample_copies_.find(sampled_key);
        if (snapshot != gpu_sample_copies_.end() &&
            (snapshot->second.width != live.width ||
             snapshot->second.height != live.height ||
             snapshot->second.scale != live.scale ||
             snapshot->second.down != live.down ||
             snapshot->second.format != live.format)) {
            gpu_->release(snapshot->second);
            gpu_sample_copies_.erase(snapshot);
            snapshot = gpu_sample_copies_.end();
        }
        if (snapshot == gpu_sample_copies_.end()) {
            snapshot = gpu_sample_copies_
                           .emplace(sampled_key,
                                    gpu_->create_texture(live.width,
                                                         live.height, {},
                                                         live.format, 1,
                                                         live.scale, live.down))
                           .first;
        }
        gpu_->copy(live, snapshot->second, stream::CopyWhy::rt_snapshot);
        return snapshot->second;
    }

    // GX2 can reinterpret one image as linear or sRGB. Keep both host
    // formats for correct blending and sampling, resolving only on a change
    // of view after a write. All work remains ordered in the GPU stream.
    void resolve_rgba8_view(const TargetKey& key) {
        if (!rt_formats_on_ || !surface_cache_on_) return;
        const auto other = surface_cache_.newer_rgba8_view(key);
        if (!other) return;
        const auto src = gpu_targets_.find(*other);
        if (src == gpu_targets_.end()) return;
        const bool from_srgb = std::get<3>(*other) == 0x41A;
        const auto& source = src->second;
        const auto format = from_srgb ? HostFormat::rgba8 : HostFormat::rgba8_srgb;
        auto dest = gpu_targets_.find(key);
        if (dest == gpu_targets_.end()) {
            dest = gpu_targets_.emplace(key, gpu_->create_target(
                source.width, source.height, {}, format, source.scale, source.down)).first;
        }
        if (source.scale != dest->second.scale || source.down != dest->second.down ||
            dest->second.format != format) return;
        const auto& view = from_srgb ? rgba8_view_shader<true>() : rgba8_view_shader<false>();
        WiiUGpu::Raster raster;
        raster.key = (uint64_t{1} << 63) | (uint64_t{0xF} << 34);
        constexpr std::array<uint32_t, 4> zero{};
        constexpr std::array<uint32_t, 3> indices{0, 1, 2};
        const std::array<WiiUGpu::Texture, 1> sampled{source};
        gpu_->draw({0xD0D0D0D0u, from_srgb ? 0xD0D0D0D5u : 0xD0D0D0D6u, 0u},
                   view, dest->second, {}, indices, zero, zero, {}, sampled, {}, &raster);
        surface_cache_.on_view_resolve(key, *other);
    }

    template<bool Srgb>
    static const LatteTranslation& rgba8_view_shader() {
        return shcache::rgba8_view_shader<Srgb>();
    }

    struct LayeredTarget {
        WiiUGpu::Texture texture;
        std::vector<uint64_t> versions;
    };
    std::map<std::tuple<TargetKey, uint32_t, bool>, LayeredTarget, KeyLess> layered_targets_;

    // Assemble GPU-written colour slices into a 3D texture or cube face array.
    // The host attachments stay 2D. Each face/mip is copied once per write.
    std::optional<WiiUGpu::Texture> layered_target(
        uint32_t descriptor, const Surface& value, bool volume) {
        const auto key = target_key(value);
        const uint32_t layers = desc_read32(descriptor + 0x0C);
        const auto first = rt_first_layer(gpu_targets_, key, layers);
        if (first == gpu_targets_.end()) return {};
        auto& array = layered_targets_[{key, layers, volume}];
        if (!array.texture.handle) {
            const auto& target = first->second;
            const uint32_t levels = !volume && rt_mip_on_ ? std::max(1u, desc_read32(descriptor + 0x10)) : 1u;
            const uint32_t w = target.gw();
            const uint32_t h = target.gh();
            array.texture = gpu_->create_texture_array(w, h, layers, {}, levels, target.format, volume);
            array.texture.width = target.width;
            array.texture.height = target.height;
            array.texture.scale = target.scale;
            array.texture.down = target.down;
            array.versions.resize(layers * array.texture.levels);
        }
        for (uint32_t level = 0; level < array.texture.levels; ++level) {
            const auto base = target_key(surface_level(descriptor, level));
            for (uint32_t face = 0; face < layers; ++face) {
                const auto face_key = rt_face_key(base, face);
                const auto* state = surface_cache_.find(face_key);
                auto& version = array.versions[level * layers + face];
                if (!state || !state->gpu_valid || version == state->write_order) continue;
                const auto it = gpu_targets_.find(face_key);
                if (it == gpu_targets_.end() || it->second.format != array.texture.format ||
                    it->second.scale != array.texture.scale ||
                    it->second.down != array.texture.down) continue;
                gpu_->copy(it->second, array.texture,
                           volume ? stream::CopyWhy::volume_slice : stream::CopyWhy::color_array,
                           face, level);
                version = state->write_order;
                if (visual_trace_on_ && visual_trace_active()) {
                    std::fprintf(stderr, "LAYER-RT image=%08X slice=%u mip=%u swap=%llu\n",
                                 value.image, face, level, static_cast<unsigned long long>(swap_count_));
                }
            }
        }
        last_sample_src_ = TexSource::rt_gpucopy;
        return array.texture;
    }

    WiiUGpu::Texture gpu_null_texture() {
        if (gpu_null_texture_.handle == nullptr) {
            static constexpr std::array<uint8_t, 4> transparent{};
            gpu_null_texture_ = gpu_->create_texture(1, 1, transparent);
        }
        last_sample_src_ = TexSource::null_texture;
        return gpu_null_texture_;
    }

    struct BlockView {
        uint64_t generation{};
        WiiUGpu::Texture texture{};
    };
    std::map<TextureKey, BlockView, KeyLess> block_views_;

    // Resolve an integer render target reinterpreted as a compressed texture.
    // Do this only for a live GPU write with matching block geometry. RAM
    // contains the previous image until the guest explicitly reads it back.
    std::optional<WiiUGpu::Texture> block_view(const Surface& value, uint32_t descriptor) {
        rd32census::Scope rd32_scope(rd32census::kTexData);  // nxsnapspan census tag
        const uint32_t fmt = bc_export_format(value.format);
        if (!fmt || !value.image || !surface_cache_on_ || !rt_formats_on_) return {};
        const uint32_t nx = (value.width + 3) / 4, ny = (value.height + 3) / 4;
        const TargetKey base{value.image, nx, ny, fmt};
        const SurfaceState* latest = nullptr;
        auto found = gpu_targets_.end();
        for (auto it = gpu_targets_.lower_bound(base); it != gpu_targets_.end(); ++it) {
            const auto& key = it->first;
            if (std::get<0>(key) != value.image || std::get<1>(key) != nx ||
                std::get<2>(key) != ny || std::get<3>(key) != fmt) break;
            if (std::get<8>(key) != value.color_slice ||
                it->second.format != HostFormat::rgba32f) continue;
            const auto* state = surface_cache_.find(key);
            if (state && state->gpu_valid && (!latest || state->write_order > latest->write_order)) {
                latest = state;
                found = it;
            }
        }
        if (!latest) return {};
        auto& view = block_views_[texture_key(value)];
        if (!view.texture.handle || view.generation != latest->write_order) {
            const auto generation = latest->write_order;
            flush_gpu_clear(found->first);
            auto pixels = decode_bc_export(value.format, value.width, value.height,
                                           gpu_->download_raw(found->second));
            if (pixels.empty()) return {};
            apply_component_map(value.component_map, pixels);
            const auto levels = NWII_CACHED_GETENV("NWIIU_TEX_MIPS") != nullptr
                                    ? desc_read32(descriptor + 0x10) : 1u;
            auto texture = gpu_->create_texture(value.width, value.height, pixels,
                                                 cube_format(value), levels);
            if (view.texture.handle) gpu_->release(view.texture);
            view = {generation, texture};
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE"))
                std::fprintf(stderr, "BC-VIEW %08X %ux%u format=%X source=%X\n",
                             value.image, value.width, value.height, value.format, fmt);
        }
        last_sample_src_ = TexSource::rt_cpucopy;
        return view.texture;
    }

    WiiUGpu::Texture gpu_sampled_texture(
        uint32_t descriptor, const TargetKey* output_key = nullptr,
        uint32_t sampler_address = 0) {
        last_sample_src_ = TexSource::null_texture;
        if (descriptor == 0) {
            return {};
        }
        auto value = surface(descriptor);
        if (!valid_gx2_texture_extent(value.width, value.height)) {
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr)
                std::fprintf(stderr,
                             "GPU-INVALID-EXTENT descriptor=%08X image=%08X %ux%u format=%X\n",
                             descriptor, value.image, value.width, value.height, value.format);
            return gpu_null_texture();
        }
        const auto dim = desc_read32(descriptor);
        if ((cube_on() && dim == 3u && gx2_cube_faces(desc_read32(descriptor + 0x0C))) ||
            (tex_array_on() && dim == 2u) ||
            (color_array_on_ && dim == kGx2SurfaceDim2DArray)) {
            if (auto array = layered_target(descriptor, value, dim == 2u)) return *array;
        }
        if (rt_mip_on_ && sampler_address != 0) {
            // wwhd6 NWIIU_RT_MIP: a sampler pinned to one LOD (or a view that
            // starts at a deeper mip) reads that level's own host target.
            const auto desc = decode_gx2_sampler(
                mem_.read32(sampler_address, 0),
                mem_.read32(sampler_address + 4, 0), 0);
            const uint32_t level = rt_mip_sample_level(
                desc_read32(descriptor + 0x74),
                desc_read32(descriptor + 0x78), desc.min_lod, desc.max_lod);
            if (level > 0) {
                const auto level_value = surface_level(descriptor, level);
                if (gpu_targets_.find(target_key(level_value)) !=
                    gpu_targets_.end()) {
                    value = level_value;
                }
            }
        }
        if (dim == 1 && bc_export_format(value.format)) {
            if (auto view = block_view(value, descriptor)) return *view;
        }
        const auto target_key_value = target_key(value);
        resolve_rgba8_view(target_key_value);
        // NWIIU_SURFACE_CACHE=1: the cache decides which GPU-resident
        // surface backs this sample (exact key, else same backing image);
        // the map walk below is the legacy equivalent.
        std::optional<TargetKey> cached_source;
        if (surface_cache_on_) {
            cached_source = surface_cache_.gpu_source(target_key_value);
            if (cached_source) {
                surface_cache_.touch(*cached_source).roles |= kRoleSampled;
            }
        }
        if (gpu_copy_on_) {
            if (const auto found = surface_cache_.gpu_source(target_key_value)) {
                flush_gpu_clear(*found);
            }
        }
        if (const auto target = gpu_targets_.find(target_key_value);
            target != gpu_targets_.end() &&
            (!surface_cache_on_ || cached_source == target_key_value)) {
            if (const auto direct = gpu_direct_target_sample(
                    target_key_value, target->first, target->second,
                    output_key, value);
                direct.handle != nullptr) {
                return direct;
            }
            // ponytail: CPU snapshot avoids render-target sampling hazards;
            // replace with a GPU copy when this path is performance-critical.
            if (const auto gpu = rt_snapshot_gpu(target_key_value, target->second)) {
                return *gpu;
            }
            last_sample_src_ = TexSource::rt_cpucopy;
            const auto pixels = gpu_->download(target->second);
            if (NWII_CACHED_GETENV("NWIIU_GPU_SOURCE_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "GPU-SOURCE target image=%08X first=%u,%u,%u,%u\n",
                             value.image, pixels[0], pixels[1], pixels[2],
                             pixels[3]);
            }
            if (auto snapshot = gpu_sample_copies_.find(target_key_value);
                snapshot != gpu_sample_copies_.end()) {
                gpu_->upload(snapshot->second, pixels);
                return snapshot->second;
            }
            return gpu_sample_copies_
                .emplace(target_key_value,
                         gpu_->create_texture(value.width, value.height, pixels))
                .first->second;
        }
        // Only targets with this view's image address can share its backing
        // (rt_same_backing); walk that key range, not the whole map.
        std::optional<WiiUGpu::Texture> aliased;
        for_each_same_backing(
            gpu_targets_, target_key_value,
            [&](const TargetKey& candidate_key, const WiiUGpu::Texture& candidate) {
            if (surface_cache_on_ &&
                !(cached_source && *cached_source == candidate_key)) {
                return false;
            }
            aliased = [&]() -> WiiUGpu::Texture {
                // A GX2 texture view can describe the same backing image with
                // reduced logical dimensions while preserving its full pitch and
                // allocation size. Sample the live GPU target instead of stale
                // guest memory, retaining the dimensions of the backing image.
                if (const auto direct = gpu_direct_target_sample(
                        target_key_value, candidate_key, candidate, output_key,
                        value);
                    direct.handle != nullptr) {
                    return direct;
                }
                if (const auto gpu = rt_snapshot_gpu(target_key_value, candidate)) {
                    return *gpu;
                }
                last_sample_src_ = TexSource::rt_cpucopy;
                const auto pixels = gpu_->download(candidate);
                if (auto snapshot = gpu_sample_copies_.find(target_key_value);
                    snapshot != gpu_sample_copies_.end()) {
                    gpu_->upload(snapshot->second, pixels);
                    return snapshot->second;
                }
                if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
                    std::fprintf(stderr,
                                 "GPU-SOURCE-ALIAS image=%08X view=%ux%u backing=%ux%u\n",
                                 value.image, value.width, value.height,
                                 std::get<1>(candidate_key),
                                 std::get<2>(candidate_key));
                }
                return gpu_sample_copies_
                    .emplace(target_key_value,
                             gpu_->create_texture(std::get<1>(candidate_key),
                                                  std::get<2>(candidate_key),
                                                  pixels))
                    .first->second;
            }();
            return true;
        });
        if (aliased) return *aliased;
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
            static uint32_t miss_logs = 0;
            if (miss_logs++ < 12) {
                std::fprintf(stderr,
                             "GPU-SOURCE-MISS image=%08X %ux%u size=%08X fmt=%08X pitch=%u mode=%u targets=",
                             value.image, value.width, value.height,
                             value.image_size, value.format, value.pitch,
                             value.mode);
                for (const auto& [key, target] : gpu_targets_) {
                    static_cast<void>(target);
                    if (std::get<0>(key) == value.image) {
                        std::fprintf(stderr, " %ux%u,size=%08X,fmt=%08X",
                                     std::get<1>(key), std::get<2>(key),
                                     std::get<4>(key), std::get<3>(key));
                    }
                }
                std::fputc('\n', stderr);
            }
        }
        if (cube_on() && desc_read32(descriptor) == 3u &&
            gx2_cube_faces(desc_read32(descriptor + 0x0C)) && value.image != 0) {
            const auto layers = desc_read32(descriptor + 0x0C);
            if (!valid_layered_upload(value.width, value.height, layers, 4, false) ||
                value.image_size == 0 || value.image_size % layers != 0 ||
                uint64_t{value.image} + value.image_size > (uint64_t{1} << 32))
                throw std::runtime_error("invalid cube texture layout");
            const auto key = std::make_tuple(texture_key(value), dim, desc_read32(descriptor + 0x0C),
                                             desc_read32(descriptor + 0x10));
            if (const auto found = gpu_cube_textures_.find(key);
                found != gpu_cube_textures_.end()) {
                if (!layered_upload_stale(value)) {
                    last_sample_src_ = TexSource::static_upload;
                    return found->second;
                }
                gpu_->release(found->second);  // rewritten in place: upload again
                gpu_cube_textures_.erase(found);
            } else {
                layered_upload_stale(value);  // record the first signature
            }
            const uint32_t slice = value.image_size / layers;
            std::vector<uint8_t> all;
            all.reserve(size_t{value.width} * value.height * layers * 4);
            for (uint32_t face = 0; face < layers; ++face) {
                Surface s = value;
                s.image = value.image + face * slice;
                s.image_size = slice;
                // macro-tiled array slices rotate the bank/pipe swizzle by 2
                // per slice (fitted on the harbour cube maps, faces 0..5 =
                // 0,2,4,6,0,2)
                s.swizzle = gx2_array_slice_swizzle(value.swizzle, face);
                auto px = decoded_pixels(s);
                px.resize(static_cast<size_t>(value.width) * value.height * 4, 0);
                all.insert(all.end(), px.begin(), px.end());
            }
            const uint32_t guest_mips = desc_read32(descriptor + 0x10);
            if (NWII_CACHED_GETENV("NWIIU_VISUAL_TRACE") != nullptr) {
                uint64_t sum = 0;
                for (const uint8_t b : all) sum += b;
                std::fprintf(stderr, "CUBE tex image=%08X %ux%u fmt=%X slice=%u mips=%u mean=%.1f\n",
                             value.image, value.width, value.height, value.format,
                             slice, guest_mips,
                             all.empty() ? 0.0 : double(sum) / double(all.size()));
            }
            if (const char* d = NWII_CACHED_GETENV("NWIIU_TARGET_DUMP_DIR");
                d != nullptr && NWII_CACHED_GETENV("NWIIU_VISUAL_TRACE") != nullptr) {
                std::filesystem::create_directories(d);
                for (uint32_t face = 0; face < layers; ++face) {
                    const auto png = png_encode_rgba8(
                        all.data() + static_cast<size_t>(face) * value.width *
                                         value.height * 4,
                        value.width, value.height);
                    char name[96];
                    std::snprintf(name, sizeof(name), "cube_%08X_f%u.png",
                                  value.image, face);
                    std::ofstream out(std::filesystem::path(d) / name,
                                      std::ios::binary);
                    out.write(reinterpret_cast<const char*>(png.data()),
                              static_cast<std::streamsize>(png.size()));
                }
                std::vector<uint8_t> raw(value.image_size);
                mem_.read_bytes(value.image, raw, 0);
                char rname[96];
                std::snprintf(rname, sizeof(rname), "cube_%08X_%x_%x_%x.raw",
                              value.image, value.pitch, value.mode, value.swizzle);
                std::ofstream rout(std::filesystem::path(d) / rname,
                                   std::ios::binary);
                rout.write(reinterpret_cast<const char*>(raw.data()),
                           static_cast<std::streamsize>(raw.size()));
            }
            last_sample_src_ = TexSource::static_upload;
            return gpu_cube_textures_
                .emplace(key, gpu_->create_texture_array(
                                  value.width, value.height, layers, all,
                                  guest_mips > 1 ? guest_mips : 1u,
                                  cube_format(value)))
                .first->second;
        }
        if (const auto depth_array = gpu_depth_array(descriptor)) {
            // wwhd4 NWIIU_DEPTH_ARRAY: GPU-rendered depth slices as one array
            // (the mask made this slot a sampler2DArray: gpu_depth_array_slot)
            last_sample_src_ = TexSource::depth_gpu;
            return *depth_array;
        }
        if (static_array_texture(descriptor)) {
            // wwhd2 NWIIU_TEX_ARRAY: 2D array (dim 5) = every slice uploaded
            // into one array texture, static content, cached by key like the
            // cube maps (the PS samples it as sampler2DArray at (s, t, slice)).
            const auto key = std::make_tuple(texture_key(value), dim, desc_read32(descriptor + 0x0C),
                                             desc_read32(descriptor + 0x10));
            if (const auto found = gpu_cube_textures_.find(key);
                found != gpu_cube_textures_.end()) {
                if (!layered_upload_stale(value)) {
                    last_sample_src_ = TexSource::static_upload;
                    return found->second;
                }
                gpu_->release(found->second);  // rewritten in place: upload again
                gpu_cube_textures_.erase(found);
            } else {
                layered_upload_stale(value);  // record the first signature
            }
            auto slices = gx2_array_slices(value.image, value.image_size,
                                           desc_read32(descriptor + 0x0C),
                                           value.swizzle);
            if (slices.empty()) {  // uneven size: one slice, as before
                slices.push_back({value.image, value.image_size, value.swizzle});
            }
            std::vector<uint8_t> all;
            for (const auto& slice : slices) {
                Surface s = value;
                s.image = slice.image;
                s.image_size = slice.size;
                s.swizzle = slice.swizzle;
                auto px = decoded_pixels(s);
                px.resize(static_cast<size_t>(value.width) * value.height * 4, 0);
                all.insert(all.end(), px.begin(), px.end());
            }
            const uint32_t guest_mips = desc_read32(descriptor + 0x10);
            if (NWII_CACHED_GETENV("NWIIU_VISUAL_TRACE") != nullptr) {
                std::fprintf(stderr, "TEX-ARRAY image=%08X %ux%u fmt=%X slices=%zu mips=%u\n",
                             value.image, value.width, value.height, value.format,
                             slices.size(), guest_mips);
            }
            last_sample_src_ = TexSource::static_upload;
            return gpu_cube_textures_
                .emplace(key, gpu_->create_texture_array(
                                  value.width, value.height,
                                  static_cast<uint32_t>(slices.size()), all,
                                  guest_mips > 1 ? guest_mips : 1u,
                                  cube_format(value)))
                .first->second;
        }
        if (const auto depth = gpu_sampled_depth(value)) {
            last_sample_src_ = TexSource::depth_gpu;
            return *depth;
        }
        last_sample_src_ = gx2_is_depth_format(value.format)
                               ? TexSource::depth_ram_fallback
                               : TexSource::static_upload;
        if (value.image == 0) return gpu_null_texture();
        const auto key = texture_key(value);
        gpu_texture_used_[key] = swap_count_;  // nxm4 NWIIU_TEX_BUDGET_MB LRU stamp
        if (const auto found = gpu_textures_.find(key);
            found != gpu_textures_.end()) {
            bool use_cached = true;
            if (!tex_preload_adopted_.empty()) {
                if (const auto ad = tex_preload_adopted_.find(key); ad != tex_preload_adopted_.end()) {
                    const TexPreloadAdopted info = ad->second;
                    tex_preload_adopted_.erase(ad);
                    tex_preload_adopted_bytes_ -= std::min(tex_preload_adopted_bytes_, info.bytes);
                    if (tex_preload_verify(key, value, info)) {
                        ++tex_preload_stats_.hits;
                    } else {
                        use_cached = false;
                    }
                }
            }
            if (use_cached) {
                if (pkt_probe_ != nullptr) [[unlikely]]  // nxdrawpkt slot 2: the static path, for the packet
                    *pkt_probe_ = {true, &found->second, key, value, last_sample_src_};
                refresh_gpu_texture(key, value, found->second);
                if (NWII_CACHED_GETENV("NWIIU_GPU_SOURCE_TRACE") != nullptr) {
                    std::fprintf(stderr, "GPU-SOURCE cached image=%08X\n",
                                 value.image);
                }
                return found->second;
            }
            // else: the adopted texture was dropped (stale); decode below
        }
        framecost::Scope tex_cost(framecost::Texture);
        if (texpreload::mode() != 0) tex_preload_first_use(key, value);
        if (value.format == 0x823u) {
            std::vector<uint8_t> pixels;
            decode_rgba32f(value, pixels, HostFormat::rgba32f);
            return create_static_texture(key, value, descriptor, pixels);
        }
        // cscemu NWIIU_TEX_BC_NATIVE: BCn as native GPU BC (detile only).
        if (tex_bc_native_mode() != 0 && !movie_tag(value)) {
            if (auto native = create_bc_native(key, value, descriptor)) {
                if (texture_revalidate_ && !snapshot_async()) {
                    validate_texture_signature(
                        gpu_texture_sigs_[key], swap_count_,
                        [&] { return content_signature(mem_, value); });
                }
                flightrec::rec(flightrec::EvTexture, value.image,
                               uint64_t{value.width} << 32 | value.height,
                               value.format, 1);
                return gpu_textures_.emplace(key, *native).first->second;
            }
        }
        auto pixels = decoded_pixels(value);
        if (pixels.empty()) {  // movie frame no longer in the store
            pixels.assign(static_cast<size_t>(value.width) * value.height * 4, 0);
        }
        if (const auto tag = movie_tag(value)) {
            movie_tex_serials_[key] = tag->serial;
            trace_movie_upload(value, *tag);
        }
        if (NWII_CACHED_GETENV("NWIIU_GPU_DEBUG_SAMPLE") != nullptr &&
            value.image == 0x1EB65000) {
            for (size_t offset = 0; offset < pixels.size(); offset += 4) {
                pixels[offset] = 255;
                pixels[offset + 1] = 0;
                pixels[offset + 2] = 0;
                pixels[offset + 3] = 255;
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_GPU_SOURCE_TRACE") != nullptr) {
            std::fprintf(stderr,
                         "GPU-SOURCE static image=%08X first=%u,%u,%u,%u\n",
                         value.image, pixels[0], pixels[1], pixels[2],
                         pixels[3]);
        }
        // pmgrain NWIIU_TEX_DUMP_DIR=<dir>: write every decoded static texture
        // (level 0, RGBA8) as <dir>/tex_<image>_<w>x<h>_<fmt>.pam. Diagnostic.
        if (const char* dir = NWII_CACHED_GETENV("NWIIU_TEX_DUMP_DIR");
            dir != nullptr && pixels.size() >= size_t{value.width} * value.height * 4) {
            char path[512];
            std::snprintf(path, sizeof(path), "%s/tex_%08X_%ux%u_%X.pam", dir,
                          value.image, value.width, value.height, value.format);
            if (FILE* f = std::fopen(path, "wb")) {
                std::fprintf(f, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n",
                             value.width, value.height);
                std::fwrite(pixels.data(), 1, size_t{value.width} * value.height * 4, f);
                std::fclose(f);
            }
        }
        return create_static_texture(key, value, descriptor, pixels);
    }

    // First-use creation of a static (CPU-decoded) sampled texture from its
    // level-0 RGBA8 or RGBA32F pixels: signature record, mips, sRGB/snorm format,
    // upload. Shared by the draw path and NWIIU_TEX_PRELOAD adoption.
    WiiUGpu::Texture& create_static_texture(const TextureKey& key, const Surface& value,
                                            uint32_t descriptor,
                                            const std::vector<uint8_t>& pixels) {
        if (texture_revalidate_ && !snapshot_async()) {
            validate_texture_signature(
                gpu_texture_sigs_[key], swap_count_,
                [&] { return content_signature(mem_, value); });
        }
        flightrec::rec(flightrec::EvTexture, value.image,
                       uint64_t{value.width} << 32 | value.height,
                       value.format, 1);
        if (value.format == 0x823u) {
            // create_texture only auto-uploads RGBA8-family formats.
            auto texture = gpu_->create_texture(value.width, value.height, {}, HostFormat::rgba32f);
            try {
                gpu_->upload(texture, pixels);
                return gpu_textures_.emplace(key, texture).first->second;
            } catch (...) {
                gpu_->release(texture);
                throw;
            }
        }
        // pmvisual: NWIIU_TEX_MIPS=1 builds a GPU mip chain for textures the
        // guest gave mips (only level 0 is decoded); NWIIU_TEX_SRGB=1 (needs
        // RT_FORMATS) uploads GX2 sRGB-typed (0x400) RGBA8 / BC1-3 data as an
        // sRGB texture so sampling linearises like the console.
        static const bool tex_mips =
            NWII_CACHED_GETENV("NWIIU_TEX_MIPS") != nullptr;
        static const bool tex_srgb =
            NWII_CACHED_GETENV("NWIIU_TEX_SRGB") != nullptr;
        const uint32_t guest_mips = desc_read32(descriptor + 0x10);
        HostFormat tex_format = HostFormat::rgba8;
        if (tex_srgb && rt_formats_on_ && (value.format & 0x400u) != 0) {
            const uint32_t hw = value.format & 0x3Fu;
            if (hw == 0x1A || hw == 0x31 || hw == 0x32 || hw == 0x33) {
                tex_format = HostFormat::rgba8_srgb;
            }
        }
        if (snorm_bc5(value)) {
            tex_format = HostFormat::rgba8_snorm;
        }
        if (tex_mips && guest_mips > 1 && tex_guest_mips_on() && !movie_tag(value)) {
            auto texture = gpu_->create_texture(value.width, value.height, {},
                                                tex_format, guest_mips);
            if (texture.levels > 1) {
                const auto g = guest_mips_of(descriptor, value, texture.levels);
                const auto levels = guest_mip_pixels(value, g);
                if (!levels.empty()) {
                    guest_mips_[key] = g;
                }
                gpu_->upload_levels(texture, pixels, levels);  // empty: generated
                if (NWII_CACHED_GETENV("NWIIU_TEX_MIPS_LOG") != nullptr) {
                    std::fprintf(stderr, "TEX-MIPS image=%08X %ux%u fmt=%X guest=%u host=%u guest_levels=%zu\n",
                                 value.image, value.width, value.height, value.format,
                                 guest_mips, texture.levels, levels.size());
                }
            } else {
                gpu_->upload(texture, pixels);
            }
            return gpu_textures_.emplace(key, texture).first->second;
        }
        auto& created = gpu_textures_
            .emplace(key, gpu_->create_texture(
                              value.width, value.height, pixels, tex_format,
                              tex_mips && guest_mips > 1 ? guest_mips : 1u))
            .first->second;
        if (NWII_CACHED_GETENV("NWIIU_TEX_MIPS_LOG") != nullptr) {
            std::fprintf(stderr, "TEX-MIPS image=%08X %ux%u fmt=%X guest=%u host=%u guest_levels=0\n",
                         value.image, value.width, value.height, value.format,
                         guest_mips, created.levels);
        }
        return created;
    }

    // textfix2: cube maps and 2D arrays (NWIIU_CUBE / NWIIU_TEX_ARRAY) are
    // uploaded once and were cached by key with no content check, so an image
    // the guest rewrites in place (a font sheet reused for the next banner:
    // Yoshi "TIME'S UP!" sampled the previous text's glyphs) kept the first
    // upload. Same once-per-swap sampled signature as 2D textures
    // (refresh_gpu_texture); NWIIU_TEX_REVALIDATE=0 or
    // NWIIU_TEX_LAYERED_REVALIDATE=0 restores the old behaviour.
    bool layered_upload_stale(const Surface& value) {
        static const bool layered_on = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_TEX_LAYERED_REVALIDATE");
            return v == nullptr || std::string_view(v) != "0";
        }();
        const auto key = texture_key(value);
        if (snapshot_async()) {
            return texture_revalidate_ && layered_on && current_async_ != nullptr &&
                   current_async_->refresh.count(key) != 0;
        }
        return texture_upload_stale(texture_revalidate_ && layered_on, gpu_layered_sigs_[key],
                                    swap_count_, [&] { return content_signature(mem_, value); });
    }

    // Content signature of a guest-memory image (bounded read, one span).
    template <typename Memory>
    static uint64_t content_signature(const Memory& memory,
                                      const Surface& value,
                                      TextureSampleSignature* sample_cache = nullptr,
                                      TextureSampleMemo* live_memo = nullptr) {
        constexpr uint32_t kMaxBytes = 16u << 20;
        const uint32_t bytes = std::min<uint32_t>(
            value.image_size != 0 ? value.image_size
                                  : value.pitch * value.height,
            kMaxBytes);
        if (tex_sig_fast_sample()) {
            // pmspeed3: the signature samples <= 4096 words, so read just those
            // words in place instead of copying the whole texture.
            if constexpr (requires(const Memory& m) {
                              m.visit_bytes(uint32_t{0}, uint64_t{0},
                                            uint32_t{0},
                                            [](const uint8_t*, size_t) {});
                          }) {
                if (bytes != 0) {
                    // One pass collects the chunk pointers (no copy): a single
                    // contiguous chunk for a flat mapping, one per 4 KiB page
                    // (first one starts at the image) for paged memory.
                    thread_local std::vector<const uint8_t*> chunks;
                    chunks.clear();
                    const size_t lead = value.image & 0xFFFu;
                    bool ok = false;
                    try {
                        ok = memory.visit_bytes(
                            value.image, bytes, 0,
                            [&](const uint8_t* p, size_t) {
                                chunks.push_back(p);
                            });
                    } catch (const std::exception&) {
                        return 0;  // same as the copy path
                    }
                    if (ok && !chunks.empty()) {
                        if (live_memo != nullptr && chunks.size() == 1)
                            return live_memo->signature(value.image, {chunks[0], bytes});
                        if (sample_cache != nullptr && chunks.size() == 1)
                            return sample_cache->signature({chunks[0], bytes});
                        return texture_signature_chunks(bytes, lead, chunks);
                    }
                }
            }
        }
        thread_local std::vector<uint8_t> buffer;
        buffer.resize(bytes);
        try {
            memory.read_bytes(value.image, buffer, 0);
        } catch (const std::exception&) {
            return 0;  // unreadable: stable signature, never "changed"
        }
        return texture_signature(buffer);
    }

    // The guest may rewrite a sampled image in place (video planes) and
    // GX2Invalidate often has no usable range, so the cached upload is
    // validated against a content signature, once per swap per texture.
    // Async mode: the guest thread decides (it owns live memory) and lists
    // the changed keys in the command; the render thread only sees snapshots.
    // pmgrain NWIIU_TEX_GUEST_MIPS=1: decode the guest's authored mip levels
    // 1..n-1 (the console samples those; the generated chain is a box filter
    // of level 0 and keeps detail the game's own mips fade out). Empty when
    // any level cannot be laid out or decoded (caller keeps generated mips).
    // pmgrain NWIIU_TEX_GUEST_MIPS: where a static texture's own mip levels live
    struct GuestMips {
        uint32_t base1{};                      // level 1 address
        std::array<uint32_t, 13> offsets{};    // level n>=2 at base1 + offsets[n-1]
        uint32_t levels{};
    };
    static bool tex_guest_mips_on() {
        static const bool on = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_TEX_GUEST_MIPS");
            return v != nullptr && v[0] != '\0' && v[0] != '0';
        }();
        return on;
    }
    GuestMips guest_mips_of(uint32_t descriptor, const Surface& value,
                            uint32_t levels) const {
        GuestMips g;
        const uint32_t mip_ptr = desc_read32(descriptor + 0x2C);
        const uint32_t offset0 = desc_read32(descriptor + 0x40);
        g.base1 = mip_ptr != 0 ? mip_ptr
                               : value.image + (offset0 != 0 ? offset0 : value.image_size);
        for (uint32_t i = 1; i < 13; ++i) {
            g.offsets[i] = desc_read32(descriptor + 0x40 + 4u * i);
        }
        // 2D textures only (dim 1); arrays / 3D / cube keep generated mips
        g.levels = desc_read32(descriptor + 0x00) == 1 ? levels : 0u;
        return g;
    }
    std::vector<std::vector<uint8_t>> guest_mip_pixels(const Surface& value,
                                                       const GuestMips& g) {
        std::vector<std::vector<uint8_t>> out;
        if (g.levels <= 1) {
            return out;
        }
        try {
            for (uint32_t level = 1; level < g.levels && level < 14; ++level) {
                const auto lay = latte_mip_level_layout(value.mode, value.format,
                                                        value.width, value.height, level);
                if (!lay) {
                    return {};
                }
                Surface s = value;
                s.width = std::max<uint32_t>(1u, value.width >> level);
                s.height = std::max<uint32_t>(1u, value.height >> level);
                s.mode = lay->tile_mode;
                s.pitch = lay->pitch;
                s.image = g.base1 + (level == 1 ? 0u : g.offsets[level - 1]);
                s.image_size = lay->size;
                out.push_back(decoded_pixels(s));
                // pmsblock: with NWIIU_TEX_RAW_DUMP naming the base image, print
                // each authored level's first column (narrow ramps).
                if (const char* l = NWII_CACHED_GETENV("NWIIU_TEX_RAW_DUMP");
                    l != nullptr && tex_raw_listed(l, value.image)) {
                    std::string col;
                    const auto& px = out.back();
                    for (uint32_t y = 0; y < s.height && y < 32; ++y) {
                        char h[12];
                        const size_t o = static_cast<size_t>(y) * s.width * 4;
                        std::snprintf(h, sizeof(h), " %02x%02x%02x%02x", px[o], px[o + 1], px[o + 2], px[o + 3]);
                        col += h;
                    }
                    std::fprintf(stderr, "TEX-GUEST-MIP image=%08X level=%u %ux%u mode=%u at=%08X col0:%s\n",
                                 value.image, level, s.width, s.height, s.mode, s.image, col.c_str());
                }
            }
        } catch (const std::exception& error) {
            static int logged = 0;
            if (logged++ < 8) {
                std::fprintf(stderr, "TEX-GUEST-MIPS fallback image=%08X: %s\n",
                             value.image, error.what());
            }
            return {};
        }
        return out;
    }
    // cscemu NWIIU_TEX_BC_NATIVE (default off): sampled BC1/BC3/BC4/BC5
    // textures go to the GPU as native BC blocks, detiled on the CPU (Cemu:
    // LatteToMtl BC pixel formats + TextureDecoder_BC* block detile), instead
    // of a CPU decode to RGBA8 (4-8x the bytes). Only where the RGBA8 path's
    // component map is a no-op for that format (gx2_bcn.h bc_native_map_ok),
    // whole-block sizes, unorm (or sRGB like the RGBA8 path) and a supported
    // GPU format; anything else keeps the CPU decode. 1 = mipped textures get
    // the guest's own BC mip levels (Cemu, the console) instead of a GPU
    // generated chain; 2 = single-level textures only.
    static uint32_t tex_bc_native_mode() {
        static const uint32_t mode = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_TEX_BC_NATIVE");
            if (v == nullptr || v[1] != '\0') return 0u;
            return v[0] == '1' ? 1u : v[0] == '2' ? 2u : 0u;
        }();
        return mode;
    }
    struct BcNative {
        GuestMips mips;  // levels <= 1: single level
    };
    // Level 0 (+ guest mips 1..levels-1) as packed BC blocks.
    bool bc_native_levels(const Surface& value, const BcNative& bc, uint32_t levels,
                          std::vector<std::vector<uint8_t>>& out) {
        framecost::Scope dec_cost(framecost::TexDecode);
        const uint32_t bb = bc_native_block_bytes(value.format);
        if (bb == 0) return false;
        out.assign(std::max<uint32_t>(1u, levels), {});
        std::vector<uint8_t> bulk;
        const auto level = [&](const Surface& s, std::vector<uint8_t>& dst) {
            if (s.image_size == 0 || s.image_size > (64u << 20)) return false;
            bulk.resize(s.image_size);
            mem_.read_bytes(s.image, bulk, 0);
            return bc_detile_blocks(
                s.width, s.height, bb, bulk.data(), bulk.size(),
                [&](uint32_t bx, uint32_t by) -> size_t {
                    return tiled_offset(bx, by, s.pitch, s.mode, s.swizzle, bb);
                },
                dst);
        };
        if (!level(value, out[0])) return false;
        for (uint32_t i = 1; i < out.size(); ++i) {
            if (bc.mips.levels <= i) return false;
            const auto lay = latte_mip_level_layout(value.mode, value.format, value.width,
                                                    value.height, i);
            if (!lay) return false;
            Surface s = value;
            s.width = std::max<uint32_t>(1u, value.width >> i);
            s.height = std::max<uint32_t>(1u, value.height >> i);
            s.mode = lay->tile_mode;
            s.pitch = lay->pitch;
            s.image = bc.mips.base1 + (i == 1 ? 0u : bc.mips.offsets[i - 1]);
            s.image_size = lay->size;
            if (!level(s, out[i])) return false;
        }
        return true;
    }
    std::optional<WiiUGpu::Texture> create_bc_native(const TextureKey& key, const Surface& value,
                                                     uint32_t descriptor) {
        static const bool tex_mips = NWII_CACHED_GETENV("NWIIU_TEX_MIPS") != nullptr;
        static const bool tex_srgb = NWII_CACHED_GETENV("NWIIU_TEX_SRGB") != nullptr;
        const uint32_t hw = value.format & 0x3Fu;
        const uint32_t map = comp_replicate_on()
                                 ? comp_map_replicate(hw, value.component_map, comp_replicate_mask())
                                 : value.component_map;
        const auto host = bc_native_host(value.format, map, value.width, value.height,
                                         tex_srgb && rt_formats_on_);
        if (!host || !gpu_->bc_supported(*host)) return std::nullopt;
        BcNative bc;
        uint32_t levels = 1;
        const uint32_t guest_mips = desc_read32(descriptor + 0x10);
        if (tex_mips && guest_mips > 1) {
            // the RGBA8 path would build a mip chain: take the guest's levels
            if (tex_bc_native_mode() == 2) return std::nullopt;
            levels = std::min<uint32_t>(guest_mips,
                                        WiiUGpu::mip_levels_for(value.width, value.height));
            bc.mips = guest_mips_of(descriptor, value, levels);
            if (bc.mips.levels <= 1) return std::nullopt;  // not a plain 2D texture
        }
        std::vector<std::vector<uint8_t>> data;
        try {
            if (!bc_native_levels(value, bc, levels, data)) return std::nullopt;
        } catch (const std::exception&) {
            return std::nullopt;
        }
        auto texture = gpu_->create_bc_texture(value.width, value.height, *host, data);
        if (texture.handle == nullptr) return std::nullopt;
        bc_native_[key] = bc;
        ++bc_native_count_;
        if ((bc_native_count_ & (bc_native_count_ - 1)) == 0) {
            std::fprintf(stderr, "TEX-BC-NATIVE textures=%llu last image=%08X %ux%u fmt=%X levels=%u\n",
                         static_cast<unsigned long long>(bc_native_count_), value.image,
                         value.width, value.height, value.format, texture.levels);
        }
        return texture;
    }

    void refresh_gpu_texture(const TextureKey& key, const Surface& value,
                             WiiUGpu::Texture& texture) {
        if (const auto tag = movie_tag(value)) {
            // The guest bytes behind a tag never change (only the tag does),
            // so the content signature cannot see a new frame: compare serials.
            auto& last = movie_tex_serials_[key];
            if (last == tag->serial) {
                return;
            }
            framecost::Scope tex_cost(framecost::Texture);
            auto pixels = decoded_pixels(value);
            if (pixels.empty()) {
                return;  // frame gone: keep the previous picture
            }
            last = tag->serial;
            trace_movie_upload(value, *tag);
            flightrec::rec(flightrec::EvTexture, value.image,
                           uint64_t{value.width} << 32 | value.height,
                           value.format, 2);
            gpu_->upload(texture, pixels);
            return;
        }
        if (!texture_revalidate_) {
            return;
        }
        bool changed = false;
        if (snapshot_async()) {
            changed = current_async_ != nullptr &&
                      current_async_->refresh.count(key) != 0;
        } else if (gen_tex_on_ && gen_map_->usable()) {
            // nxgen: the image range's write generation, read before hashing
            const uint32_t bytes = std::min<uint32_t>(
                value.image_size != 0 ? value.image_size : value.pitch * value.height, 16u << 20);
            const uint32_t gen = gen_map_->range_gen(value.image, bytes);
            bool bad = false;
            changed = validate_texture_signature_gen(
                          gpu_texture_sigs_[key], swap_count_, gen, gen_cfg_.fast, gen_cfg_.verify,
                          gen_render_,
                          [&] {
                              return content_signature(mem_, value, nullptr, live_tex_memo_.get());
                          },
                          &bad) == TextureValidation::changed;
            if (bad && wgen::mismatch_log_slot())
                std::fprintf(stderr, "nxgen-mismatch kind=tex addr=%08X size=%u gen=%u class=%s swap=%llu\n",
                             value.image, bytes, gen, wgen::address_class(value.image),
                             static_cast<unsigned long long>(swap_count_));
        } else {
            changed = validate_texture_signature(
                          gpu_texture_sigs_[key], swap_count_,
                          [&] {
                              return content_signature(mem_, value, nullptr, live_tex_memo_.get());
                          }) ==
                      TextureValidation::changed;
        }
        if (!changed) {
            return;
        }
        flightrec::rec(flightrec::EvTexture, value.image,
                       uint64_t{value.width} << 32 | value.height,
                       value.format, 2);
        try {
            if (texture.format == HostFormat::rgba32f) {
                std::vector<uint8_t> pixels;
                decode_rgba32f(value, pixels, texture.format);
                gpu_->upload(texture, pixels);
                return;
            }
            if (const auto bc = bc_native_.find(key); bc != bc_native_.end()) {
                std::vector<std::vector<uint8_t>> levels;
                if (bc_native_levels(value, bc->second, texture.levels, levels)) {
                    gpu_->upload_bc_levels(texture, levels);
                } else {
                    std::fprintf(stderr, "TEX-BC-NATIVE refresh failed image=%08X\n", value.image);
                }
                return;
            }
            const auto guest = guest_mips_.find(key);
            if (guest != guest_mips_.end() && texture.levels > 1) {
                const auto level0 = decoded_pixels(value);
                gpu_->upload_levels(texture, level0,
                                    guest_mip_pixels(value, guest->second));
            } else {
                gpu_->upload(texture, decoded_pixels(value));
            }
        } catch (const std::exception& error) {
            std::fprintf(stderr, "GPU texture refresh failed image=%08X: %s\n",
                         value.image, error.what());
        }
    }
    // unisize NWIIU_UNIFORM_RANGE: c[] vectors the pair's shaders never read (SPIR-V scan, memoised per
    // translation content key; unknown or a key collision = no holes). Storage is never erased: queued uniform
    // slots point into it.
    struct UniformHoleEntry {
        size_t vs_words{}, fs_words{};
        std::vector<unirange::Hole> vs, fs;
    };
    struct KeyHash {
        size_t operator()(const std::array<uint64_t, 2>& k) const { return size_t(k[0] * 0x9E3779B97F4A7C15ull ^ k[1]); }
    };
    std::unordered_map<std::array<uint64_t, 2>, UniformHoleEntry, KeyHash> uniform_holes_;
    void announce_uniform_holes(const LatteTranslation& t, const std::vector<uint32_t>& vs_image,
                                const std::vector<uint32_t>& ps_image) {
        if (!unirange::enabled() || !gpu_ || uniform_direct_mode_ != unidirect::Mode::Off) return;
        gpu_->clear_holes();
        if (t.cache_key[0] == 0 && t.cache_key[1] == 0) return;
        auto it = uniform_holes_.find(t.cache_key);
        if (it == uniform_holes_.end()) {
            UniformHoleEntry e;
            e.vs_words = t.vertex_spirv.size();
            e.fs_words = t.fragment_spirv.size();
            e.vs = unirange::scan_c_extent(t.vertex_spirv, 1).holes();
            e.fs = unirange::scan_c_extent(t.fragment_spirv, 3).holes();
            it = uniform_holes_.emplace(t.cache_key, std::move(e)).first;
        }
        const auto& e = it->second;
        if (e.vs_words != t.vertex_spirv.size() || e.fs_words != t.fragment_spirv.size()) return;  // lean/collision
        // images shorter than the c[] bank are not the known layout
        if (!e.vs.empty() && vs_image.size() >= 1024)
            gpu_->set_holes(0, vs_image.data(), uint32_t(vs_image.size() * 4), e.vs.data(), uint32_t(e.vs.size()));
        if (!e.fs.empty() && ps_image.size() >= 1024)
            gpu_->set_holes(1, ps_image.data(), uint32_t(ps_image.size() * 4), e.fs.data(), uint32_t(e.fs.size()));
    }
    std::vector<uint32_t> gpu_uniforms(
        std::span<const uint32_t> registers,
        std::span<const Gx2UniformBlockState> blocks,
        std::span<const LatteUniformBlockRef> refs,
        std::span<const uint32_t> fetch_blocks = {},
        size_t suffix_words = 0) {
        CostScope cost(render_timing_ ? &render_cost_.uniform_ns : nullptr);
        std::vector<uint32_t> values;
        if (uniform_reserve_) {
            // Growing for block/fetch data otherwise reallocates and recopies
            // register words. Include any pixel alpha and component-map suffix.
            values.reserve(registers.size() + std::max<size_t>(1, refs.size()) * 4 +
                           fetch_blocks.size() * latte_fetch_block_vectors(fetch_blocks.size()) * 4 +
                           suffix_words);
        }
        values.insert(values.end(), registers.begin(), registers.end());
        // Each SDL_Swap32(read32(...)) restores the guest byte order on
        // little-endian hosts. Only a complete immutable span can bypass
        // the scalar path, including its per-word live fallback and audit.
        const auto upload = [this](uint32_t address, std::span<uint32_t> out) {
            rd32census::Scope rd32_scope(rd32census::kUniform);  // nxsnapspan census tag
            if constexpr (std::endian::native == std::endian::little) {
                if (const auto* bytes = mem_.captured_span(address, out.size_bytes())) {
                    std::memcpy(out.data(), bytes, out.size_bytes());
                    uni_up_words_[0] += out.size();
                    return;
                }
                // nxrender NWIIU_UNIFORM_BULK: plain live memory = one bulk copy of the guest bytes
                if (uniform_bulk_ && mem_.plain_live()) {
                    mem_.read_bytes(address, std::span<uint8_t>(reinterpret_cast<uint8_t*>(out.data()), out.size_bytes()), 0);
                    uni_up_words_[1] += out.size();
                    return;
                }
            }
            uni_up_words_[mem_.plain_live() ? 2 : 3] += out.size();
            if (snapspan::on()) [[unlikely]] {  // nxsnapspan: an uncaptured vector run from live memory in one lookup
                snapspan::read_words(
                    address, static_cast<uint32_t>(out.size()), out.data(),
                    [&](uint32_t x, uint64_t n) { return mem_.struct_span(x, n); },
                    [&](uint32_t x) { return mem_.read32(x, 0); });
                for (auto& w : out) w = SDL_Swap32(w);
                return;
            }
            for (size_t i = 0; i < out.size(); ++i)
                out[i] = SDL_Swap32(mem_.read32(address + uint32_t(i * 4), 0));
        };
        const uint32_t fetch_vectors = latte_fetch_block_vectors(fetch_blocks.size());
        const auto append_fetch_blocks = [&] {
            for (const uint32_t block : fetch_blocks) {
                const size_t first = values.size();
                values.resize(first + fetch_vectors * 4);
                if (block < blocks.size() && blocks[block].valid) {
                    const uint32_t words = std::min<uint32_t>(
                        blocks[block].size / 4, fetch_vectors * 4);
                    upload(blocks[block].address, std::span(values).subspan(first, words));
                }
            }
        };
        if (refs.empty()) {
            values.resize(values.size() + 4);
            append_fetch_blocks();
            return values;
        }
        if (!uniform_reserve_) values.reserve(values.size() + refs.size() * 4);
        for (const auto ref : refs) {
            // unbound / out-of-range uniform blocks read as zero (hardware and
            // Cemu behaviour); never a reason to fall back off the GPU path.
            const auto vec = load_uniform_vector(blocks, ref, upload);
            values.insert(values.end(), vec.begin(), vec.end());
        }
        append_fetch_blocks();
        return values;
    }
    // nxublock (ublock_bind.h): raw guest bytes of a block range, read the way the packed image reads them
    // (whole captured span, else word by word through the snapshot; never a live bulk read of a partly captured range).
    void ublock_read_raw(uint32_t address, uint32_t bytes, uint8_t* out) {
        rd32census::Scope rd32_scope(rd32census::kUniform);  // nxsnapspan census tag
        ublock::read_block_like_packed(
            address, bytes, out, [this](uint32_t a, uint32_t n) { return mem_.captured_span(a, n); },
            [this](uint32_t a) { return mem_.read32(a, 0); });
    }
    // nxublock: after the stage images are assembled. Counts what a block-bound draw would bind / copy and, in
    // verify, compares every referenced vector of the packed images with the slot model. Reads only the snapshot.
    void ublock_draw(const Gx2State& state, const LatteTranslation& translated,
                     std::span<const uint32_t> vertex_uniforms, std::span<const uint32_t> pixel_uniforms,
                     uint64_t t0) {
        auto& u = *ublock_;
        u.census.add_assemble_ns(ublock::now_ns() - t0);
        const bool gen_key = gen_map_ != nullptr && gen_map_->usable();
        // a generation names the snapshot bytes only if it moved before this command's capture (the nxgen
        // gen_epoch rule); a later bump means the snapshot may predate it: key by content (bit 63 set)
        const uint32_t epoch = current_live_ != nullptr ? current_live_->gen_epoch : ~0u;
        const auto key_of = [&](uint32_t address, uint32_t size) -> uint64_t {
            if (gen_key) {
                const uint32_t gen = gen_map_->range_gen(address, size);
                if (gen <= epoch) return gen;
            }
            u.raw.resize(size);
            ublock_read_raw(address, size, u.raw.data());
            return ublock::content_key(u.raw.data(), size) | (gen_key ? 1ull << 63 : 0);
        };
        const auto vs_plan = ublock::plan_stage(translated.vertex_uniform_blocks, translated.vertex_fetch_blocks);
        const auto ps_plan = ublock::plan_stage(translated.fragment_uniform_blocks, translated.fragment_fetch_blocks);
        u.uses.clear();
        const auto collect = [&](const ublock::StagePlan& plan, std::span<const Gx2UniformBlockState> blocks) {
            for (uint32_t i = 0; i < plan.count; ++i) {
                const uint32_t b = plan.blocks[i];
                if (b >= blocks.size() || !blocks[b].valid || blocks[b].address == 0 || blocks[b].size == 0) continue;
                u.uses.push_back({blocks[b].address, blocks[b].size, key_of(blocks[b].address, blocks[b].size)});
            }
        };
        collect(vs_plan, state.vertex_uniform_blocks);
        collect(ps_plan, state.pixel_uniform_blocks);
        ublock::DrawSample d;
        d.packed_bytes = vertex_uniforms.size_bytes() + pixel_uniforms.size_bytes();
        d.fetch_bytes = (translated.vertex_fetch_blocks.size() *
                             latte_fetch_block_vectors(translated.vertex_fetch_blocks.size()) +
                         translated.fragment_fetch_blocks.size() *
                             latte_fetch_block_vectors(translated.fragment_fetch_blocks.size())) * 16ull;
        d.regs = !state.uniforms.vertex().empty() || !state.uniforms.pixel().empty();
        d.blocks = vs_plan.count + ps_plan.count != 0;
        d.vs = vs_plan;
        d.ps = ps_plan;
        d.uses = u.uses;
        u.census.draw(d);
        if (!u.mirror) return;
        // verify (step 0b, fableublk spec): keys and bytes come from the command (capture time), never from a
        // render-time generation read or live memory
        const bool oor = ub_oor_read_enabled();
        const auto* cmd = current_live_;
        bool unkeyed = false;
        const auto stage = [&](int stage_id, std::span<const uint32_t> packed, size_t reg_words,
                               std::span<const Gx2UniformBlockState> blocks,
                               std::span<const LatteUniformBlockRef> refs, std::span<const uint32_t> fetch) {
            const auto captured_for = [&](uint32_t b) -> ublock::Captured {
                ublock::Captured c;
                if (cmd == nullptr) return c;
                const auto& blk = blocks[b];
                const uint32_t n = std::min<uint32_t>(ublock::floor16(blk.size), ublock::kMaxBindBytes);
                for (const auto& r : cmd->ublock_refs)
                    if (r.address == blk.address && r.size >= n) {
                        c.keyed = true;
                        c.gen = u.test_stale ? 0 : r.gen;  // negative control: the key never moves
                        break;
                    }
                if (!c.keyed) return c;
                if (const uint8_t* p = mem_.captured_span(blk.address, n)) c.bytes = {p, n};
                else c.keyed = false;
                return c;
            };
            const auto r = ublock::check_stage(*u.mirror, packed, reg_words, blocks, refs, fetch, oor, captured_for);
            if (r.unkeyed) {
                unkeyed = true;
                return;
            }
            const auto log = [&](const char* what, uint32_t block, uint32_t off, int& budget) {
                if (budget <= 0) return;
                --budget;
                const bool ok = block < blocks.size();
                const uint32_t addr = ok ? blocks[block].address : 0, size = ok ? blocks[block].size : 0;
                const ublock::Captured c = ok ? captured_for(block) : ublock::Captured{};
                const char* who = "-";
                if (gen_map_ != nullptr && gen_map_->who_enabled() && ok) {
                    const uint32_t w = gen_map_->range_who(addr, size);
                    who = w < wgen::kSources ? wgen::kSourceNames[w] : "never";
                }
                std::fprintf(stderr,
                             "nxublock-mismatch kind=%s swap=%llu draw#=%llu stage=%s block=%u addr=%08X size=%u "
                             "gen=%llu off=%u class=%s who=%s bad=%u stale=%u\n",
                             what, static_cast<unsigned long long>(swap_count_),
                             static_cast<unsigned long long>(state.draw_count), stage_id == 0 ? "vs" : "ps", block,
                             addr, size, static_cast<unsigned long long>(c.gen), off, wgen::address_class(addr), who,
                             r.v.bad, r.stale);
            };
            if (r.v.bad != 0) log("bad", r.v.first_bad_block, r.v.first_bad_off, ublock_log_budget_);
            if (r.stale != 0)
                log("stale", static_cast<uint32_t>(std::countr_zero(r.stale_blocks)), r.stale_off, ublock_stale_budget_);
            u.census.add_verify(r.v, r.stale);
        };
        stage(0, vertex_uniforms, state.uniforms.vertex().size(), state.vertex_uniform_blocks,
              translated.vertex_uniform_blocks, translated.vertex_fetch_blocks);
        stage(1, pixel_uniforms, state.uniforms.pixel().size(), state.pixel_uniform_blocks,
              translated.fragment_uniform_blocks, translated.fragment_fetch_blocks);
        if (unkeyed) u.census.add_unkeyed();
    }
    // nxublock step 1 (=1): bind every block a block-bound stage reads. Slot key = the generation the command's
    // snapshot captured the block at (ublock_refs, the step-0b rule), bytes = that snapshot; a block without a
    // capture key is read the way the packed image reads it and keyed by its content. A new key takes a new GPU
    // slot (Mirror + ChunkBacking), an unchanged one binds the slot it already has: no bytes move.
    static bool ublock_chunk_cb(void* ctx, uint32_t bytes, uint8_t*& cpu, uint64_t& gpu) {
        auto* self = static_cast<WiiURenderer*>(ctx);
        return self->gpu_ != nullptr && self->gpu_->ublock_chunk(bytes, cpu, gpu);
    }
    void ublock_bind_init() {
        auto& u = *ublock_;
        u.backing = std::make_unique<ublock::ChunkBacking>(&WiiURenderer::ublock_chunk_cb, this);
        u.bind_mirror = std::make_unique<ublock::Mirror>(8u << 20, u.backing.get(), u.retire_swaps);
        uint64_t handle = 0;
        if (!u.backing->alloc(ublock::kMaxBindBytes, u.zero_cpu, u.zero_gpu, handle)) {
            u.bind_broken = true;
            std::fprintf(stderr, "nxublock: no GPU memory for block slots: blocks read zero (fail counted)\n");
            return;
        }
        std::memset(u.zero_cpu, 0, ublock::kMaxBindBytes);
    }
    // False: a block of a bound stage has no GPU copy and no zero slot to stand in (no GPU memory at all); the
    // draw must not bind GPU address 0 (a fault on the first read), so the caller takes the fallback.
    bool ublock_bind_draw(const Gx2State& state, const LatteTranslation& translated,
                          std::span<const uint32_t> vertex_uniforms, std::span<const uint32_t> pixel_uniforms,
                          uint64_t t0) {
        auto& u = *ublock_;
        if (!u.bind_mirror) ublock_bind_init();
        bool no_memory = false;  // nxreview1225
        u.census.add_assemble_ns(ublock::now_ns() - t0);
        const auto* cmd = current_live_;
        u.uses.clear();
        bool any_blocks = false;
        const auto stage = [&](int sid, bool bound, std::span<const Gx2UniformBlockState> blocks,
                               std::span<const LatteUniformBlockRef> refs, std::span<const uint32_t> fetch,
                               std::span<const uint32_t> regs, ublock::StagePlan& plan_out) {
            auto& binds = u.binds[sid];
            binds.clear();
            plan_out = ublock::plan_stage(refs, fetch);
            if (plan_out.count != 0) any_blocks = true;
            if (!bound) {
                if (plan_out.count != 0) u.census.add_packed_draw();
                return;
            }
            const ublock::StagePlan& plan = plan_out;
            std::array<const ublock::Mirror::Slot*, ublock::kGuestBlocks> slot_of{};
            std::array<std::span<const uint8_t>, ublock::kGuestBlocks> cap{};
            uint32_t zero = 0, stale = 0;
            for (uint32_t i = 0; i < plan.count; ++i) {
                const uint32_t b = plan.blocks[i];
                const uint32_t need = plan.vectors[i] * 16u;
                const bool valid = b < blocks.size() && blocks[b].valid && blocks[b].address != 0 && blocks[b].size != 0;
                if (!valid || u.bind_broken) {
                    if (u.zero_gpu == 0) {  // nxreview1225: no zero slot either
                        no_memory = true;
                        u.census.add_fail();
                        continue;
                    }
                    binds.push_back({1 + i, ublock::slot_bytes(0, need), u.zero_gpu});
                    ++zero;
                    if (valid) u.census.add_fail();
                    continue;
                }
                const auto& blk = blocks[b];
                const uint32_t n = std::min<uint32_t>(ublock::floor16(blk.size), ublock::kMaxBindBytes);
                uint64_t key = 0;
                bool keyed = false;
                if (cmd != nullptr) {
                    for (const auto& r : cmd->ublock_refs)
                        if (r.address == blk.address && r.size >= n) {
                            if (const uint8_t* p = mem_.captured_span(blk.address, n)) {
                                keyed = true;
                                key = u.test_stale ? 0 : r.gen;  // negative control: the key never moves
                                cap[b] = {p, n};
                            }
                            break;
                        }
                }
                if (!keyed) {  // read like the packed image, key by content (bit 63: never equal to a generation)
                    u.raw.resize(n);
                    ublock_read_raw(blk.address, n, u.raw.data());
                    key = ublock::content_key(u.raw.data(), n) | (1ull << 63);
                    cap[b] = {u.raw.data(), n};
                    u.census.add_unkeyed();
                }
                bool fresh = false;
                const auto fill = [&](uint8_t* d, uint32_t m) { std::memcpy(d, cap[b].data(), std::min<uint32_t>(m, n)); };
                const ublock::Mirror::Slot* slot = u.bind_mirror->use_ptr(blk.address, blk.size, key, need, fill, &fresh);
                if (slot != nullptr && u.bind_verify && !fresh && n != 0 &&
                    std::memcmp(slot->data.data(), cap[b].data(), n) != 0) {
                    ++stale;  // same key, other bytes: a generation the map missed
                    u.bind_mirror->refill(blk.address, blk.size, fill);
                    slot = u.bind_mirror->find(blk.address, blk.size);
                }
                if (slot == nullptr) {
                    if (u.zero_gpu == 0) no_memory = true;  // nxreview1225 (bind_broken covers it; kept local)
                    else binds.push_back({1 + i, ublock::slot_bytes(0, need), u.zero_gpu});
                    ++zero;
                    u.census.add_fail();
                    continue;
                }
                if (u.test_nozero && fresh && slot->data.size() > n)  // negative control: garbage tail
                    std::memset(slot->cpu + n, 0xA5, slot->data.size() - n);
                slot_of[b] = slot;
                if (!keyed) cap[b] = {};  // u.raw is reused by the next block
                binds.push_back({1 + i, static_cast<uint32_t>(slot->data.size()), slot->gpu});
                u.uses.push_back({blk.address, blk.size, key});
            }
            u.census.add_bound_draw(static_cast<uint32_t>(binds.size()), zero);
            if (!u.bind_verify) return;
            // verify: the packed image this stage would have pushed vs the bound GPU copies, every referenced vector
            gpu_uniforms_direct(u.packed, regs, blocks, refs, fetch, 0, ublock_zero_scratch_);
            const auto r = ublock::verify_stage(
                u.packed, regs.size(), blocks, refs, fetch, false, [&](uint32_t b) -> std::span<const uint8_t> {
                    if (b >= slot_of.size() || slot_of[b] == nullptr) return {};
                    return {slot_of[b]->cpu, slot_of[b]->data.size()};
                });
            if ((r.bad != 0 || stale != 0) && ublock_log_budget_ > 0) {
                --ublock_log_budget_;
                std::fprintf(stderr,
                             "nxublock-mismatch kind=%s swap=%llu draw#=%llu stage=%s block=%u off=%u bad=%u stale=%u\n",
                             r.bad != 0 ? "bad" : "stale", static_cast<unsigned long long>(swap_count_),
                             static_cast<unsigned long long>(state.draw_count), sid == 0 ? "vs" : "ps",
                             r.first_bad_block, r.first_bad_off, r.bad, stale);
            }
            u.census.add_verify(r, stale);
        };
        ublock::DrawSample d;
        stage(0, translated.vertex_ubind, state.vertex_uniform_blocks, translated.vertex_uniform_blocks,
              translated.vertex_fetch_blocks, state.uniforms.vertex(), d.vs);
        stage(1, translated.fragment_ubind, state.pixel_uniform_blocks, translated.fragment_uniform_blocks,
              translated.fragment_fetch_blocks, state.uniforms.pixel(), d.ps);
        if (no_memory) {  // nxreview1225: nothing of this draw is bound
            u.binds[0].clear();
            u.binds[1].clear();
        }
        if (gpu_ != nullptr) {
            gpu_->set_ublock_binds(0, u.binds[0]);
            gpu_->set_ublock_binds(1, u.binds[1]);
        }
        d.packed_bytes = vertex_uniforms.size_bytes() + pixel_uniforms.size_bytes();
        d.regs = !state.uniforms.vertex().empty() || !state.uniforms.pixel().empty();
        d.blocks = any_blocks;
        d.uses = u.uses;
        u.census.draw(d);
        return !no_memory;
    }
    unidirect::ZeroTails ublock_zero_scratch_;
    void ublock_swap(unsigned long long swap) {
        auto& u = *ublock_;
        ublock::Mirror::Stats ms{};
        ublock::Mirror* m = u.mode == ublock::Mode::On ? u.bind_mirror.get() : u.mirror.get();
        if (m) m->end_frame();
        if (m && u.census.reports_next()) ms = m->take_stats();  // the window's slot traffic
        const auto line = u.census.end_frame(swap, u.mode,
                                             gen_map_ != nullptr && gen_map_->usable() ? "gen" : "hash",
                                             m, m ? &ms : nullptr);
        if (!line.empty()) framelog::print("%s\n", line.c_str());
    }
    int ublock_log_budget_{16}, ublock_stale_budget_{16};
    // nxublock step 0b: verify captures whole blocks and keys slots by capture-time generation (any thread)
    bool ublock_whole() const {
        return ublock_ != nullptr && (ublock_->mode == ublock::Mode::Verify || ublock_->mode == ublock::Mode::On);
    }
    // nucp S1 NWIIU_UNIFORM_DIRECT: the gpu_uniforms image into a reused
    // vector with room for `tail_words` appended later (no reallocation).
    void gpu_uniforms_direct(std::vector<uint32_t>& out,
                             std::span<const uint32_t> registers,
                             std::span<const Gx2UniformBlockState> blocks,
                             std::span<const LatteUniformBlockRef> refs,
                             std::span<const uint32_t> fetch_blocks, size_t tail_words,
                             unidirect::ZeroTails& zero, size_t reg_words = SIZE_MAX) {
        CostScope cost(render_timing_ ? &render_cost_.uniform_ns : nullptr);
        const auto upload = [this](uint32_t address, std::span<uint32_t> words) {
            rd32census::Scope rd32_scope(rd32census::kUniform);  // nxsnapspan census tag
            if constexpr (std::endian::native == std::endian::little) {
                if (const auto* bytes = mem_.captured_span(address, words.size_bytes())) {
                    std::memcpy(words.data(), bytes, words.size_bytes());
                    uni_up_words_[0] += words.size();
                    return;
                }
                if (uniform_bulk_ && mem_.plain_live()) {  // nxrender NWIIU_UNIFORM_BULK
                    mem_.read_bytes(address, std::span<uint8_t>(reinterpret_cast<uint8_t*>(words.data()), words.size_bytes()), 0);
                    uni_up_words_[1] += words.size();
                    return;
                }
            }
            uni_up_words_[mem_.plain_live() ? 2 : 3] += words.size();
            if (snapspan::on()) [[unlikely]] {  // nxsnapspan: an uncaptured vector run from live memory in one lookup
                snapspan::read_words(
                    address, static_cast<uint32_t>(words.size()), words.data(),
                    [&](uint32_t x, uint64_t n) { return mem_.struct_span(x, n); },
                    [&](uint32_t x) { return mem_.read32(x, 0); });
                for (auto& w : words) w = SDL_Swap32(w);
                return;
            }
            for (size_t i = 0; i < words.size(); ++i)
                words[i] = SDL_Swap32(mem_.read32(address + uint32_t(i * 4), 0));
        };
        // nxregspan: a register extent needs the buffer-state tracking of assemble_reuse (same image)
        if (zfill_skip_ || reg_words != SIZE_MAX)
            unidirect::assemble_reuse(out, zero, registers, blocks, refs, fetch_blocks, tail_words, upload, reg_words);
        else
            unidirect::assemble(out, registers, blocks, refs, fetch_blocks, tail_words, upload);
    }


    // Guest shader program bytes copied out, so a translation can run on a
    // worker thread without touching guest memory (pmasync).
    struct OwnedShaderInput {
        std::vector<uint32_t> vs_regs, ps_regs;
        std::vector<uint8_t> vs, ps, fs;
        uint32_t ps_cube_mask{};
        bool operator==(const OwnedShaderInput&) const = default;  // inltrans2 dedupe
        LatteShaderInput view() const {
            LatteShaderInput input{vs_regs, vs, ps_regs, ps, fs};
            input.ps_cube_mask = ps_cube_mask;
            return input;
        }
    };

    OwnedShaderInput read_shader_input(const Gx2State& state) {
        rd32census::Scope rd32_scope(rd32census::kShader);  // nxsnapspan census tag
        const RenderMemory& m1 = s1mem();  // nxresolve1: S1 reads the resolving command's memory
        const auto words = [&m1](uint32_t address, uint32_t count) {
            std::vector<uint32_t> values(count);
            for (uint32_t i = 0; i < count; ++i) {
                values[i] = m1.read32(address + i * 4, 0);
            }
            return values;
        };
        const auto bytes = [&m1](uint32_t descriptor, uint32_t size_offset,
                                  uint32_t data_offset) {
            const uint32_t size =
                m1.read32(descriptor + size_offset, 0);
            const uint32_t data =
                gx2_shader_address(m1, descriptor, data_offset);
            std::vector<uint8_t> values(size);
            m1.read_bytes(data, values, 0);
            return values;
        };
        OwnedShaderInput in;
        in.vs_regs = words(state.vertex_shader_address, 0xD0 / 4);
        in.ps_regs = words(state.pixel_shader_address, 0xA4 / 4);
        in.vs = bytes(state.vertex_shader_address, 0xD0, 0xD4);
        in.ps = bytes(state.pixel_shader_address, 0xA4, 0xA8);
        in.fs = bytes(state.fetch_shader_address, 0x08, 0x0C);
        in.ps_cube_mask = ps_cube_mask(state);
        return in;
    }

    // nxm4 NWIIU_SPIRV_LEASE=1: the memos keep a translation without its SPIR-V when the disk cache can give it
    // back (wiiu_gpu.h build_pipeline reloads it for a pipeline that is not built yet).
    static void lean_translation(LatteTranslation& t) {
        static const bool on = [] {
            const char* v = std::getenv("NWIIU_SPIRV_LEASE");
            return v != nullptr && v[0] == '1';
        }();
        if (!on) return;
        drawdirect::note_before_lean(t);  // nxdrawdirect: keep the c[] extents the SPIR-V gives
        spirvlease::make_lean(t, [](const std::array<uint64_t, 2>& k) {
            auto* cache = shcache::ShaderCache::instance();
            return cache != nullptr && cache->disk().has_translation(shcache::ShaderKey{k[0], k[1]});
        });
    }

    static LatteTranslation translate_input(const LatteShaderInput& input,
                                              bool bypass_cache = false) {
        if (auto* cache = shcache::ShaderCache::instance();
            cache != nullptr && !bypass_cache) {
            LatteTranslation t = cache->translate(input);  // disk cache, else translate
            lean_translation(t);
            return t;
        }
        return translate_latte(input);
    }

    // NWIIU_GLSL_DUMP_PS=<hex,hex>: write the translated GLSL of these pixel
    // shader addresses (cache hits do not keep GLSL). Diagnostics only.
    static void glsl_dump_ps(uint32_t ps_address, const LatteShaderInput& input) {
        const char* list = NWII_CACHED_GETENV("NWIIU_GLSL_DUMP_PS");
        if (list == nullptr) {
            return;
        }
        char needle[16];
        std::snprintf(needle, sizeof(needle), "%X", ps_address);
        if ((std::string(",") + list + ",").find(std::string(",") + needle + ",") ==
            std::string::npos) {
            return;
        }
        const auto t = translate_latte(input);
        const char* dir = NWII_CACHED_GETENV("NWIIU_SHADER_DUMP");
        const auto stem = std::filesystem::path(dir != nullptr ? dir : ".") /
                          (std::string("glsl_") + needle);
        std::filesystem::create_directories(stem.parent_path());
        std::ofstream(stem.string() + ".vert.glsl") << t.vertex_glsl;
        std::ofstream(stem.string() + ".frag.glsl") << t.fragment_glsl;
    }

    LatteTranslation translate_shader(const Gx2State& state,
                                      bool bypass_cache = false) {
        const auto owned = read_shader_input(state);
        glsl_dump_ps(state.pixel_shader_address, owned.view());
        if (const char* v = NWII_CACHED_GETENV("NWIIU_FRAGDEPTH_LOG"); v != nullptr && v[0] == '1') {
            // address -> content hash, for building a NWIIU_DISCARD_FRAGDEPTH_PS list
            static std::mutex m;
            static std::unordered_set<uint32_t> seen;
            std::lock_guard lock(m);
            if (seen.insert(state.pixel_shader_address).second)
                std::fprintf(stderr, "PS-HASH addr=%X hash=%016llx\n", state.pixel_shader_address,
                             static_cast<unsigned long long>(
                                 latte_ps_program_hash(owned.view().ps_program)));
        }
        return translate_input(owned.view(), bypass_cache);
    }

    // nxcard: one compile-card frame (window cleared to the card colour, card drawn without the full-screen
    // blend, audio button, present) and the time it took, for the steady pacing below. Stamps the frame as a
    // runtime card so the Switch splash layer lets it through.
    uint64_t present_compile_card(const progress::View& view, uint64_t dump_n = 0) {
        const uint64_t t0 = progress::now_ms();
        begin_progress_frame();
        const bool card_on = progress::card_enabled();
        const bool boot_bg = draw_boot_background();  // bootimg: the title's own boot picture under the card
        if (!boot_bg) {
            if (card_on) {
                SDL_SetRenderDrawColor(renderer_, progress::kCardBgR, progress::kCardBgG, progress::kCardBgB, 255);
            } else {
                SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
            }
            SDL_RenderClear(renderer_);
        }
        if (card_on) {
            progress::draw_card(renderer_, view, progress::now_ms(), true, boot_bg);
        }
        if (!draw_audio_button()) fail("SDL audio button");
        if (const char* dir = NWII_CACHED_GETENV("NWIIU_PRESENT_DUMP");
            dir != nullptr && dump_n != 0 && (dump_n == 1 || dump_n == 30 || dump_n == 90)) {
            std::filesystem::create_directories(dir);
            if (SDL_Surface* shot = SDL_RenderReadPixels(renderer_, nullptr)) {
                SDL_SaveBMP(shot, (std::filesystem::path(dir) / ("tailcard_" + std::to_string(dump_n) + ".bmp")).string().c_str());
                SDL_DestroySurface(shot);
            }
        }
        loadblock::runtime_card_ms().store(progress::now_ms(), std::memory_order_relaxed);
        card_frame_dump(view);
        SDL_RenderPresent(renderer_);
        return progress::now_ms() - t0;
    }

    // bootimg (NWIIU_BOOT_IMAGE, default ON; 0 = off): the title's meta/bootTvTex.tga, the picture the console shows
    // while the game loads. Read from the player's own title (folder or .wua) on first use, uploaded once as a texture.
    // Returns false (nothing drawn, caller keeps its old background) when off / missing / unreadable.
    bool boot_image_ready() {
        if (boot_img_state_ == 2) return true;
        if (boot_img_state_ == 3) return false;
        if (!bootimg::enabled(NWII_CACHED_GETENV("NWIIU_BOOT_IMAGE"))) { boot_img_state_ = 3; return false; }
        const auto root = titlecfg::title_root();
        const char* file = NWII_CACHED_GETENV("NWIIU_BOOT_IMAGE_FILE");
        if (root.empty() && (file == nullptr || file[0] == '\0')) return false;  // title not mounted yet: retry later
        bootimg::Image im;
        const bool ok = bootimg::load_title(root, im, file, NWII_CACHED_GETENV("NWIIU_WUA_TITLE"));
        if (!ok || !im.valid()) {
            std::fprintf(stderr, "BOOT-IMAGE none (root=%s)\n", root.string().c_str());
            boot_img_state_ = 3;
            return false;
        }
        SDL_Texture* t = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                           static_cast<int>(im.w), static_cast<int>(im.h));
        if (t == nullptr || !SDL_UpdateTexture(t, nullptr, im.rgba.data(), static_cast<int>(im.w * 4))) {
            if (t != nullptr) SDL_DestroyTexture(t);
            boot_img_state_ = 3;
            return false;
        }
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
        boot_tex_ = t;
        boot_w_ = im.w;
        boot_h_ = im.h;
        boot_img_state_ = 2;
        std::fprintf(stderr, "BOOT-IMAGE loaded %ux%u\n", im.w, im.h);
        return true;
    }
    // Black window + the boot picture fitted (letterboxed) to the render output. True when drawn.
    bool draw_boot_background() {
        if (!boot_image_ready()) return false;
        int w = 0, h = 0;
        if (!SDL_GetRenderOutputSize(renderer_, &w, &h) || w <= 0 || h <= 0) return false;
        SDL_SetRenderTarget(renderer_, nullptr);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
        SDL_RenderClear(renderer_);
        const auto r = bootimg::fit_rect(boot_w_, boot_h_, static_cast<float>(w), static_cast<float>(h));
        const SDL_FRect dst{r.x, r.y, r.w, r.h};
        SDL_RenderTexture(renderer_, boot_tex_, nullptr, &dst);
        return true;
    }
    // The very first frame: the boot picture alone, before the scan / journal / list work (the card follows on top).
    void present_boot_image_first() {
        if (boot_first_done_ || !present_geometry::window_presentable(SDL_GetWindowFlags(window_))) return;
        if (!boot_image_ready()) return;
        boot_first_done_ = true;
        begin_progress_frame();
        if (!draw_boot_background()) return;
        loadblock::runtime_card_ms().store(progress::now_ms(), std::memory_order_relaxed);
        card_frame_dump(progress::View{});
        SDL_RenderPresent(renderer_);
    }
    int boot_img_state_{0};  // 0 not tried yet, 2 loaded, 3 off / none
    bool boot_first_done_{false};
    SDL_Texture* boot_tex_{nullptr};
    uint32_t boot_w_{}, boot_h_{};

    // nxcard NWIIU_CARD_DUMP=<dir> (default off, test aid): CARD-FRAME log lines (n, ms since the first card frame,
    // fraction) for the first 8 card frames and every 15th, and card_<n>.ppm for frames 1-4 and every 30th (max 24),
    // so a rig run proves the card is up from frame 1 and moves at the intended rate (no desktop screenshots).
    void card_frame_dump(const progress::View& view) {
        const char* dir = NWII_CACHED_GETENV("NWIIU_CARD_DUMP");
        if (dir == nullptr || dir[0] == '\0') return;
        const uint64_t n = ++card_dump_n_;
        const uint64_t now = progress::now_ms();
        if (n == 1) card_dump_t0_ = now;
        if (n <= 8 || n % 15 == 0) {
            std::fprintf(stderr, "CARD-FRAME n=%llu t_ms=%llu mode=%s phase=%u done=%llu total=%llu eta_ms=%llu\n",
                         static_cast<unsigned long long>(n), static_cast<unsigned long long>(now - card_dump_t0_),
                         progress::mode_name(view.mode), view.phase, static_cast<unsigned long long>(view.done),
                         static_cast<unsigned long long>(view.total), static_cast<unsigned long long>(view.eta_ms));
        }
        if ((n <= 4 || n % 30 == 0) && card_dump_files_ < 24) {
            if (SDL_Surface* shot = SDL_RenderReadPixels(renderer_, nullptr)) {
                char name[48];
                std::snprintf(name, sizeof name, "card_%05llu.ppm", static_cast<unsigned long long>(n));
                const std::string path = std::string(dir) + "/" + name;
                if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
                    std::fprintf(f, "P6\n%d %d\n255\n", shot->w, shot->h);
                    std::vector<uint8_t> row(static_cast<size_t>(shot->w) * 3);
                    for (int y = 0; y < shot->h; ++y) {
                        const uint8_t* src = static_cast<const uint8_t*>(shot->pixels) + static_cast<size_t>(y) * shot->pitch;
                        for (int x = 0; x < shot->w; ++x) {
                            row[x * 3] = src[x * 4]; row[x * 3 + 1] = src[x * 4 + 1]; row[x * 3 + 2] = src[x * 4 + 2];
                        }
                        std::fwrite(row.data(), 1, row.size(), f);
                    }
                    std::fclose(f);
                    ++card_dump_files_;
                }
                SDL_DestroySurface(shot);
            }
        }
    }
    uint64_t card_dump_n_{}, card_dump_t0_{}, card_dump_files_{};

    // Startup prewarm: replay the pipeline journal on worker threads and hold
    // the game behind the progress card until it is done (or the time cap).
    void run_startup_prewarm() {
        present_boot_image_first();
        auto* cache = shcache::ShaderCache::instance();
        const char* enable = NWII_CACHED_GETENV("NWIIU_SHADER_PREWARM");
        if (cache == nullptr || (enable != nullptr && enable[0] == '0')) {
            return;
        }
        const char* hold_env = NWII_CACHED_GETENV("NWIIU_SHADER_PREWARM_HOLD");
        const bool hold = hold_env == nullptr || hold_env[0] != '0';
        const char* max_env = NWII_CACHED_GETENV("NWIIU_SHADER_PREWARM_MAX_S");
        const uint64_t max_ms =
            (max_env != nullptr ? std::strtoull(max_env, nullptr, 10) : 180) *
            1000;
        const uint64_t start = SDL_GetTicks();
        progress::Overlay overlay;
        // nxcard: the card is up from the very first frame, before the first-launch scan check, the priority
        // sidecar read and the job start (those run before the hold loop below). 0 / 0 shows "preparing...".
        if (hold && present_geometry::window_presentable(SDL_GetWindowFlags(window_))) {
            progress::View first;
            first.mode = progress::Mode::Card;
            present_compile_card(first);
        }
        // Card loop: draws the card until done() (window events stay pumped).
        const auto hold_card = [&](const auto& done, const auto& wait) {
            while (!done()) {
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    handle_audio_button(event);
                    if (event.type == SDL_EVENT_QUIT) {
                        SDL_PushEvent(&event);  // pump_events() sees it later
                        wait();
                        break;
                    }
                }
                if (!present_geometry::window_presentable(SDL_GetWindowFlags(window_))) {
                    SDL_Delay(16);
                    continue;
                }
                auto view = overlay.step(progress::read(), progress::now_ms());
                if (view.mode != progress::Mode::Card) {
                    view.mode = progress::Mode::Card;  // job still starting
                }
                const uint64_t cost = present_compile_card(view);
                SDL_Delay(static_cast<uint32_t>(progress::card_delay_ms(cost, progress::card_period_ms())));
            }
        };
        // csshaderlist S2: first launch with a shipped list = scan the
        // player's dump first (phase "SCANNING SHADERS").
        uint64_t scan_ms = 0;
        // The scan marker of a first launch, committed only after the prewarm that used the
        // catalog completed (first_launch.h): a launch cut short scans again next time.
        std::string scan_marker_pending;
        // NWIIU_SHADER_PRETRANSLATE: translate every scanned program the list did not cover
        // (after the list prewarm below). Needs the scan's PS catalog, so a launch whose scan
        // marker matches but whose pretranslate marker does not rescans (cheap).
        bool pretr_pending = false;
        std::string pretr_want;
        uint64_t vs_programs = 0;
        const bool pretr_on = pretranslate::enabled() && !cache->read_only();
        if (titlecfg::shader_list_enabled() && !cache->read_only()) {
            const char* list = NWII_CACHED_GETENV("NWIIU_PREWARM_LIST");
            const auto toml = titlecfg::shader_config_path();
            const char* scan_env = NWII_CACHED_GETENV("NWIIU_SHADER_SCAN");
            if (list != nullptr && list[0] != '\0' && list[0] != '0' && !toml.empty() &&
                (scan_env == nullptr || scan_env[0] != '0')) {
                const auto prof = scan::load_profile(toml);
                if (!prof.profile) {
                    std::fprintf(stderr, "SHADER-PREPARE-SCAN ran=0 why=\"%s\"\n",
                                 prof.error.c_str());
                } else {
                    firstlaunch::Request req;
                    req.title_root = titlecfg::title_root();
                    req.cache_dir = cache->disk().dir();
                    req.list = list;
                    if (const char* sigs = NWII_CACHED_GETENV("NWIIU_PREWARM_SIGS")) req.sigs = sigs;
                    req.profile = *prof.profile;
                    req.stamp = cache->stamp();
                    req.defer_marker = true;
                    if (const char* t = NWII_CACHED_GETENV("NWIIU_SHADER_SCAN_THREADS")) {
                        req.threads = static_cast<unsigned>(std::strtoul(t, nullptr, 10));
                    }
                    firstlaunch::Outcome outcome;
                    const uint64_t t0 = SDL_GetTicks();
                    const std::string scan_marker = firstlaunch::marker(req.stamp, req.list, req.sigs);
                    bool scan_needed = firstlaunch::needs_scan(req.cache_dir, scan_marker);
                    if (pretr_on) {
                        pretr_want = pretranslate::marker(scan_marker, pretranslate::options_from_env(*cache));
                        if (pretranslate::needs_run(req.cache_dir, pretr_want)) {
                            pretr_pending = true;
                            if (!scan_needed) req.force = true;  // the catalog only exists in memory
                            scan_needed = true;
                        }
                    }
                    if (!scan_needed) {
                        outcome.skipped = true;
                        outcome.why = "marker";
                    } else {
                        progress::counters().phase.store(progress::kPhaseScan);
                        std::atomic<bool> scan_done{false};
                        std::thread scan_thread([&] {
                            outcome = firstlaunch::run(req);
                            scan_done.store(true, std::memory_order_release);
                        });
                        hold_card([&] { return scan_done.load(std::memory_order_acquire); },
                                  [&] { scan_thread.join(); });
                        if (scan_thread.joinable()) scan_thread.join();
                        progress::counters().phase.store(progress::kPhaseBuild);
                    }
                    scan_ms = SDL_GetTicks() - t0;
                    scan_marker_pending = outcome.marker_pending;
                    if (outcome.catalog) cache->set_ps_catalog(outcome.catalog);
                    vs_programs = outcome.report.unique_vs;
                    if (!outcome.catalog || !outcome.why.empty()) pretr_pending = false;  // scan refused / interrupted
                    std::fprintf(stderr, "%s\n", firstlaunch::log_line(outcome).c_str());
                }
            }
        }
        const uint64_t prewarm_start = SDL_GetTicks();
        const auto build_fn = [this](const shcache::PipelineRecord& record,
                                     const LatteTranslation& translated) {
            return gpu_->prewarm_pipeline(record, translated);
        };
        // NWIIU_SHADER_PREWARM_PRIORITY (default off): tiered prewarm. Tier 1 = the records the
        // resume tag's harvest journal used; the card closes once they are built and the rest of
        // the list finishes behind the game (badge). Everything not yet built when a draw needs it
        // takes the normal on-demand path, so a wrong or missing tag only costs the early close.
        std::string prio_tag;
        size_t prio_ids = 0;
        if (hold && !pretr_on && !cache->read_only()) {
            const char* spec = NWII_CACHED_GETENV("NWIIU_SHADER_PREWARM_PRIORITY");
            const char* list = NWII_CACHED_GETENV("NWIIU_PREWARM_LIST");
            const char* f = NWII_CACHED_GETENV("NWIIU_PREWARM_PRIORITY_FILE");
            // nxprewarm: an explicit sidecar (NWIIU_PREWARM_PRIORITY_FILE) is enough, the journal-only Switch packs
            // have no NWIIU_PREWARM_LIST (the sidecar default path <list>.nwpr needs one).
            const bool have_list = list != nullptr && list[0] != '\0' && list[0] != '0';
            const bool have_file = f != nullptr && f[0] != '\0';
            if (spec != nullptr && spec[0] != '\0' && spec[0] != '0' && (have_list || have_file)) {
                const char* save_root = NWII_CACHED_GETENV("NWIIU_SAVE_ROOT");  // set by the runner (--save-root)
                const auto sel = plist::select_priority(spec, have_list ? list : "", f != nullptr ? f : "",
                                                        save_root != nullptr ? save_root : "");
                if (sel.on) {
                    prio_tag = sel.tag;
                    prio_ids = sel.ids.size();
                    cache->set_prewarm_priority(sel.ids);
                    std::fprintf(stderr, "SHADER-PREWARM-PRIORITY-SETUP on tag=%s ids=%zu\n",
                                 prio_tag.c_str(), prio_ids);
                } else if (sel.tag.empty()) {
                    std::fprintf(stderr, "SHADER-PREWARM-PRIORITY-SETUP off why=\"%s\"\n", sel.why.c_str());
                } else {
                    std::fprintf(stderr, "SHADER-PREWARM-PRIORITY-SETUP off tag=%s why=\"%s\"\n",
                                 sel.tag.c_str(), sel.why.c_str());
                }
            }
        }
        const bool prio_mode = !prio_tag.empty();
        const auto log_prewarm = [this, hold, start](const shcache::PrewarmResult& done) {
            std::fprintf(stderr,
                         "SHADER-PREWARM entries=%llu built=%llu skipped=%llu "
                         "failed=%llu hold=%d ms=%llu opt_runs=%llu opt_cache=%d "
                         "unresolved_vs=%llu unresolved_ps=%llu unresolved_legacy=%llu pipelines=%zu "
                         "deadline_skipped=%llu cancelled=%llu tier1_ms=%llu tail_threads=%llu hold_extended=%d\n",
                         static_cast<unsigned long long>(done.entries),
                         static_cast<unsigned long long>(done.built),
                         static_cast<unsigned long long>(done.skipped),
                         static_cast<unsigned long long>(done.failed), hold ? 1 : 0,
                         static_cast<unsigned long long>(SDL_GetTicks() - start),
                         static_cast<unsigned long long>(spirvopt::runs()),
                         msl::opt_cache_enabled() ? 1 : 0,
                         static_cast<unsigned long long>(done.unresolved_vs),
                         static_cast<unsigned long long>(done.unresolved_ps),
                         static_cast<unsigned long long>(done.unresolved_legacy),
                         gpu_ ? gpu_->pipeline_count() : size_t{0},
                         static_cast<unsigned long long>(done.deadline_skipped),  // nxprewarm2: why records were skipped
                         static_cast<unsigned long long>(done.cancelled),
                         static_cast<unsigned long long>(done.tier1_ms),
                         static_cast<unsigned long long>(done.tail_threads), done.hold_extended ? 1 : 0);
        };
        const auto commit_scan_marker = [pending = scan_marker_pending,
                                         dir = cache->disk().dir()](const shcache::PrewarmResult& r) {
            if (pending.empty()) return;
            const bool ok = firstlaunch::commit_after_prewarm(pending, r, dir);
            std::fprintf(stderr, "SHADER-PREPARE-SCAN-MARKER %s\n",
                         ok ? "committed"
                            : (r.complete() ? "write failed"
                                            : "deferred (prewarm cut short: the next launch scans again)"));
        };
        // nxslow NWIIU_PREWARM_ALL_CORES (default on; =0 off): during the hold nothing else runs (the guest
        // starts after it), so the prewarm threads may use every host core (Switch: the guest's core 0 too).
        {
            const char* all = NWII_CACHED_GETENV("NWIIU_PREWARM_ALL_CORES");
            const bool loader = hold && !(all != nullptr && all[0] == '0');
            cache->set_prewarm_loader(loader);
            std::fprintf(stderr, "SHADER-PREWARM-THREADS n=%u host_cores=%u all_cores=%d\n",
                         shcache::prewarm_thread_count(NWII_CACHED_GETENV("NWIIU_SHADER_PREWARM_THREADS"),
                                                       threadrole::host_cores()),
                         threadrole::host_cores(), loader ? 1 : 0);
        }
        if (prio_mode) {
            // The job logs its own SHADER-PREWARM line: this function returns before it ends.
            prewarm_job_ = std::make_unique<shcache::PrewarmJob>(
                [cache, build_fn, max_ms, log_prewarm, commit_scan_marker](const std::atomic<bool>* cancel) {
                    const auto r = cache->prewarm(build_fn, 0, max_ms, cancel);
                    log_prewarm(r);
                    commit_scan_marker(r);
                    return r;
                });
        } else {
            prewarm_job_ = cache->prewarm_async(build_fn, 0, max_ms);
        }
        if (prio_mode) {
            // Tail guard: a room load whose draws would compile on demand while the background tail
            // still runs waits for the tail behind the compile card (this thread presents it).
            cache->set_tail_hold_pump([this] { return pump_tail_hold_card(); });
        }
        const auto card_done = [&] {
            return prewarm_job_->done() || (prio_mode && cache->prewarm_priority_done());
        };
        if (hold) {
            while (!card_done()) {
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    handle_audio_button(event);
                    if (event.type == SDL_EVENT_QUIT) {
                        SDL_PushEvent(&event);  // pump_events() sees it later
                        prewarm_job_->cancel();  // quit now, not after the whole list (the marker waits)
                        prewarm_job_->wait();
                        break;
                    }
                }
                if (!present_geometry::window_presentable(SDL_GetWindowFlags(window_))) {
                    SDL_Delay(16);
                    continue;
                }
                auto view = overlay.step(progress::read(), progress::now_ms());
                if (view.mode != progress::Mode::Card) {
                    view.mode = progress::Mode::Card;  // job still starting
                }
                // nxcard: steady ~30 Hz (NWIIU_CARD_HZ); a slow draw (Switch CPU canvas) still leaves the
                // prewarm threads half a core (card_delay_ms: duty <= 50 %), and the draw itself got cheaper.
                const uint64_t card_cost = present_compile_card(view);
                SDL_Delay(static_cast<uint32_t>(progress::card_delay_ms(card_cost, progress::card_period_ms())));
            }
        }
        cache->set_prewarm_loader(false);  // the hold is over: background tail threads go back to worker cores
        if (!prio_mode) {
            const auto r = prewarm_job_->wait();
            log_prewarm(r);
            commit_scan_marker(r);
        }
        uint64_t pretr_ms = 0;
        if (pretr_pending) {
            auto popts = pretranslate::options_from_env(*cache);
            popts.catalog = cache->ps_catalog().get();
            {  // the cube masks harvested play bound (the mask is draw state; the list records it)
                std::set<uint32_t> masks;
                for (const auto& rec : cache->replay_records())
                    if (!(rec.ps_full == shcache::ShaderKey{})) masks.insert(rec.ps_cube);
                popts.cube_masks.assign(masks.begin(), masks.end());
            }
            plist::StageIndex index;
            if (index.load(plist::StageIndex::path(cache->disk().dir()), cache->stamp())) {
                popts.ps_stage_keys = index.ps_stage_keys();
                popts.vs_stage_keys = index.vs_stage_keys();
            }
            auto& pc = progress::counters();
            popts.progress_done = &pc.pretr_done;
            popts.progress_total = &pc.pretr_total;
            std::atomic<bool> cancel{false};
            popts.cancel = &cancel;
            pc.phase.store(progress::kPhasePretranslate);
            std::atomic<bool> pretr_done{false};
            pretranslate::Result pres;
            const uint64_t pt0 = SDL_GetTicks();
            std::thread pretr_thread([&] {
                pres = pretranslate::run(popts);
                pretr_done.store(true, std::memory_order_release);
            });
            hold_card([&] { return pretr_done.load(std::memory_order_acquire); },
                      [&] {
                          cancel.store(true, std::memory_order_release);
                          pretr_thread.join();
                      });
            if (pretr_thread.joinable()) pretr_thread.join();
            pretr_ms = SDL_GetTicks() - pt0;
            if (!pres.cancelled) pretranslate::write_marker(cache->disk().dir(), pretr_want);
            std::fprintf(stderr, "%s\n", pretranslate::log_line(pres, vs_programs).c_str());
        }
        progress::counters().phase.store(progress::kPhaseNone);
        // csshaderlist: the whole startup prepare behind the card (scan +
        // prewarm), the number the cold/warm rehearsals report.
        std::fprintf(stderr, "SHADER-PREPARE scan_ms=%llu prewarm_ms=%llu total_ms=%llu hold=%d pretranslate_ms=%llu%s\n",
                     static_cast<unsigned long long>(scan_ms),
                     static_cast<unsigned long long>(SDL_GetTicks() - prewarm_start - pretr_ms),
                     static_cast<unsigned long long>(SDL_GetTicks() - start), hold ? 1 : 0,
                     static_cast<unsigned long long>(pretr_ms),
                     prio_mode ? (" priority=" + prio_tag + " tier1=" + std::to_string(prio_ids)).c_str() : "");
    }

    // One iteration of the tail-guard wait (ShaderCache::hold_for_prewarm_tail), on the renderer
    // thread: keep the window alive and show the compile card with the progress. Events stay
    // queued (nothing is drained, so no button-up is lost); a pending quit ends the wait.
    bool pump_tail_hold_card() {
        SDL_PumpEvents();
        if (SDL_HasEvent(SDL_EVENT_QUIT)) return false;  // stop holding; pump_events() handles the quit
        if (!present_geometry::window_presentable(SDL_GetWindowFlags(window_))) {
            SDL_Delay(16);
            return true;
        }
        auto view = progress_overlay_.step(progress::read(), progress::now_ms());
        view.mode = progress::Mode::Card;
        // Evidence for the leave gates: the card frames really are drawn (not a frozen frame).
        // SHADER-TAIL-CARD n=<frames> on the 1st and every 30th card frame; with NWIIU_PRESENT_DUMP
        // the 1st, 30th and 90th card frames are saved as tailcard_<n>.bmp (before the present).
        const uint64_t n = ++tail_card_frames_;
        if (n == 1 || n % 30 == 0) {
            std::fprintf(stderr, "SHADER-TAIL-CARD n=%llu frac=%.3f\n", static_cast<unsigned long long>(n),
                         static_cast<double>(view.fraction));
        }
        const uint64_t cost = present_compile_card(view, n);
        SDL_Delay(static_cast<uint32_t>(progress::card_delay_ms(cost, progress::card_period_ms())));
        return true;
    }
    uint64_t tail_card_frames_{};

    // Progress card / badge on top of the presented frame.
    bool draw_progress_overlay() {
        static bool first_frame = true;
        if (first_frame) {
            first_frame = false;
            std::fprintf(stderr, "SHADER-FIRSTFRAME ms=%llu\n",
                         static_cast<unsigned long long>(SDL_GetTicks()));
        }
        if (progress::card_enabled()) {
            const uint64_t now = progress::now_ms();
            auto snap = progress::read();
            if (shader_async::enabled()) {  // yoshiload NWIIU_COMPILE_OVERLAY corner badge
                const auto st = shader_async::queue().stats();
                snap.async_queued = st.queued;
                snap.async_finished = st.built + st.failed;
            }
            progress::draw_card(renderer_, progress_overlay_.step(snap, now), now);
        }
        return true;
    }

    // shader objects are re-loaded at recycled guest addresses
    // (Color Splash text/effect shaders), so the translation and pipeline
    // caches must be keyed by program content, not only by address.
    // pmfix2 NWIIU_CUBE: bit n = pixel texture slot n holds a GX2 cube map.
    // sRGB-typed (GX2 0x400) RGBA8 / BC1-3 cube faces follow NWIIU_TEX_SRGB.
    HostFormat cube_format(const Surface& value) const {
        static const bool tex_srgb = NWII_CACHED_GETENV("NWIIU_TEX_SRGB") != nullptr;
        if (tex_srgb && rt_formats_on_ && (value.format & 0x400u) != 0) {
            const uint32_t hw = value.format & 0x3Fu;
            if (hw == 0x1A || hw == 0x31 || hw == 0x32 || hw == 0x33) {
                return HostFormat::rgba8_srgb;
            }
        }
        return HostFormat::rgba8;
    }

    // wwhd2 NWIIU_TEX_ARRAY: a 2D array texture (dim 5) the array path
    // uploads from guest memory. A surface the GPU renders into (colour or
    // depth target with that image, e.g. a cascaded shadow map) keeps the old
    // single-slice path, and its slot stays a sampler2D: the mask and the
    // bound texture are decided by this one test.
    bool static_array_texture(uint32_t descriptor) const {
        if (!tex_array_on() || descriptor == 0 ||
            desc_read32(descriptor) != 5u) {
            return false;
        }
        const uint32_t image = surface(descriptor).image;
        if (image == 0) {
            return false;
        }
        if (const auto it = gpu_targets_.lower_bound(TargetKey{image, 0, 0, 0, 0, 0, 0, 0});
            it != gpu_targets_.end() && std::get<0>(it->first) == image) {
            return false;
        }
        for (const auto& [key, entry] : depth_targets_) {
            static_cast<void>(entry);
            if (std::get<0>(std::get<0>(key)) == image) {
                return false;
            }
        }
        // wwhd4 NWIIU_DEPTH_ARRAY: a slice rendered as its own depth target
        if (depth_array_enabled() && gpu_depth_array_slot(descriptor)) {
            return false;
        }
        return true;
    }

    uint32_t ps_cube_mask(const Gx2State& state) const {
        rd32census::Scope rd32_scope(rd32census::kShader);  // nxsnapspan census tag
        const bool array_on = tex_array_on();
        if (!cube_on() && !array_on) {
            return 0;
        }
        // csrender stage 2d: taken by value when the draw was queued
        if (s1_live() != nullptr && s1_live()->cube_valid &&
            &state == live_state_of(s1_live()))
            return s1_live()->cube_mask;
        // wwhd2: cube slots (dim 3) and, with NWIIU_TEX_ARRAY, 2D array slots
        // (dim 5) in bits 16+ (latte_layer_mask); gate off = the old mask.
        // The packed array key reserves its upper half for the low
        // slots' layer bits. Higher slots cannot affect this key. Keep
        // snapshots and actual sampler bindings for all slots intact.
        const auto count = state.pixel_texture_addresses.size();
        return latte_layer_mask(
            array_on ? std::min<size_t>(count, 16) : count,
            [&](size_t slot) {
                const uint32_t d = state.pixel_texture_addresses[slot];
                if (d == 0) return 0u;
                TextureView view(texture_view_, state.pixel_bindings.get(slot, d));
                const uint32_t dim = desc_read32(d);
                // Match the GPU array binding even if the first write was
                // to a nonzero layer. Static and depth bindings follow below.
                if (color_array_on_ && dim == kGx2SurfaceDim2DArray &&
                    rt_first_layer(gpu_targets_, target_key(surface(d)),
                                   desc_read32(d + 0x0C)) != gpu_targets_.end())
                    return dim;
                // Only GPU-backed volume textures have 3D storage. Leave
                // legacy static uploads on their existing flat shader path.
                if (dim == 2u && array_on)
                    return rt_first_layer(gpu_targets_, target_key(surface(d)),
                                          desc_read32(d + 0x0C)) != gpu_targets_.end() ? 2u : 1u;
                if (dim != kGx2SurfaceDim2DArray) return dim;
                const bool is_static = static_array_texture(d);
                return gx2_slot_layer_dim(dim, is_static,
                                          !is_static && gpu_depth_array_slot(d));
            },
            cube_on(), array_on);
    }

    static uint64_t mix_cube(uint64_t hash, uint32_t cube) {
        return cube == 0 ? hash : (hash ^ cube) * 1099511628211ull;
    }
    // NWIIU_SHADER_MEMO=1: at most one full hash per (vs, ps, fs) per swap
    // (cheap fingerprint check per draw; GX2Invalidate shader mode clears).
    uint64_t shader_content_hash(const Gx2State& state) {
        rd32census::Scope rd32_scope(rd32census::kShader);  // nxsnapspan census tag
        const RenderMemory& m1 = s1mem();  // nxresolve1: S1 reads the resolving command's memory
        if (shader_memo_on_) {
            // zdeep NWIIU_SHADER_MEMO_RECHECK=N (default 1 = once per swap): keep a
            // program's full hash for N swaps; fingerprint + GX2Invalidate still drop it.
            static const size_t recheck = envparse::count_at_least(
                std::getenv("NWIIU_SHADER_MEMO_RECHECK"), 1, 1);
            if (shader_memo_.recheck() != recheck) shader_memo_.set_recheck(recheck);
            const auto t0 = prep_clock();
            const uint64_t hash = shader_memo_.resolve(
                m1,
                drawprep::ShaderTriple{state.vertex_shader_address,
                                       state.pixel_shader_address,
                                       state.fetch_shader_address},
                swap_count_);
            prep_ns_shader_ += prep_since(t0);
            // pmspeed: the memo hashes program bytes only; the cube mask
            // changes the translation (NWIIU_CUBE), so mix it in.
            return mix_cube(hash, ps_cube_mask(state));
        }
        uint64_t h = 1469598103934665603ull;
        h ^= ps_cube_mask(state);
        h *= 1099511628211ull;
        const auto mix = [&h](uint32_t v) {
            h ^= v;
            h *= 1099511628211ull;
        };
        const auto program = [&](uint32_t descriptor, uint32_t size_offset,
                                 uint32_t data_offset, uint32_t regs_bytes) {
            for (uint32_t i = 0; i < regs_bytes / 4; ++i) {
                mix(m1.read32(descriptor + i * 4, 0));
            }
            const uint32_t size =
                m1.read32(descriptor + size_offset, 0);
            const uint32_t data =
                gx2_shader_address(m1, descriptor, data_offset);
            mix(size);
            for (uint32_t i = 0; i + 4 <= size && i < 0x10000; i += 4) {
                mix(m1.read32(data + i, 0));
            }
        };
        program(state.vertex_shader_address, 0xD0, 0xD4, 0xD0);
        program(state.pixel_shader_address, 0xA4, 0xA8, 0xA4);
        program(state.fetch_shader_address, 0x08, 0x0C, 0);
        return h;
    }

    // ---- pmfix NWIIU_TARGET_DUMP ----------------------------------------
    struct DumpTarget {
        unsigned slot{};
        WiiUGpu::Texture texture;
        uint32_t image{};
        uint32_t format{};
        bool active{true};
    };
    struct TargetDumpGroup {
        uint64_t swap{};
        uint64_t swap_index{};
        uint64_t last_draw{};
        uint32_t ps{};
        bool files{};  // write PNG/TDUMP
        bool range{};  // per-draw (range) mode
        bool probe{};  // TPROBE lines
        std::vector<DumpTarget> targets;
        WiiUGpu::Texture depth{};
        uint32_t depth_image{};
        bool valid{};
        bool same_set(const TargetDumpGroup& other) const {
            if (targets.size() != other.targets.size() ||
                depth_image != other.depth_image) {
                return false;
            }
            for (size_t i = 0; i < targets.size(); ++i) {
                if (targets[i].texture.handle != other.targets[i].texture.handle) {
                    return false;
                }
            }
            return true;
        }
    };

    // NWIIU_TARGET_DUMP=<list>: PNG/TDUMP files; NWIIU_TARGET_PROBE=x,y;..
    // with NWIIU_TARGET_PROBE_AT=<list> (default: the dump list): TPROBE
    // float lines. List syntax: swap[:global_lo-hi | @index_lo-hi],... where
    // the '@' index is the 0-based draw index inside the swap (= Cemu idx).
    static const std::optional<TargetDumpList>& target_dump_list() {
        static const std::optional<TargetDumpList> list = [] {
            const char* text = NWII_CACHED_GETENV("NWIIU_TARGET_DUMP");
            auto parsed = parse_target_dump_list(text);
            if (text != nullptr && !parsed) {
                std::fprintf(stderr, "TDUMP bad NWIIU_TARGET_DUMP=%s (ignored)\n", text);
            }
            return parsed;
        }();
        return list;
    }
    static const std::optional<TargetDumpList>& target_probe_list() {
        static const std::optional<TargetDumpList> list = [] {
            const char* text = NWII_CACHED_GETENV("NWIIU_TARGET_PROBE_AT");
            if (text == nullptr) {
                return target_dump_list();
            }
            auto parsed = parse_target_dump_list(text);
            if (!parsed) {
                std::fprintf(stderr, "TPROBE bad NWIIU_TARGET_PROBE_AT=%s (ignored)\n", text);
            }
            return parsed;
        }();
        return list;
    }
    static const std::optional<std::vector<ProbePoint>>& target_probe_points() {
        static const std::optional<std::vector<ProbePoint>> points = [] {
            const char* text = NWII_CACHED_GETENV("NWIIU_TARGET_PROBE");
            auto parsed = parse_probe_points(text);
            if (text != nullptr && !parsed) {
                std::fprintf(stderr, "TPROBE bad NWIIU_TARGET_PROBE=%s (ignored)\n", text);
            }
            return parsed;
        }();
        return points;
    }
    static bool target_dump_pre() {
        static const bool on = mrt_active_enabled(NWII_CACHED_GETENV("NWIIU_TARGET_DUMP_PRE"));
        return on;
    }
    // 0-based index of the draw being issued inside the current swap.
    uint64_t swap_draw_index(const Gx2State& state) const {
        return state.draw_count > swap_base_draw_ ? state.draw_count - swap_base_draw_ - 1 : 0;
    }

    // Before the draw is issued. Group mode (no draw range): the previous
    // group is written now, before this draw can overwrite a shared target.
    bool target_dump_begin(const Gx2State& state, WiiUGpu::Texture& output,
                           const std::vector<WiiUGpu::Texture>& mrt,
                           const WiiUGpu::Raster* raster,
                           TargetDumpGroup& group) {
        const auto& files = target_dump_list();
        const auto& probes = target_probe_list();
        const uint64_t index = swap_draw_index(state);
        const TargetDumpSpec* file_spec =
            files ? files->match(swap_count_, state.draw_count, index) : nullptr;
        const bool probe_here = target_probe_points() && probes &&
                                probes->match(swap_count_, state.draw_count, index) != nullptr;
        if (file_spec == nullptr && !probe_here) {
            return false;
        }
        group.swap = swap_count_;
        group.swap_index = index;
        group.valid = true;
        group.files = file_spec != nullptr;
        group.range = file_spec != nullptr && file_spec->has_range;
        group.probe = probe_here;
        group.last_draw = state.draw_count;
        group.ps = state.pixel_shader_address;
        const auto add = [&](unsigned slot, const WiiUGpu::Texture& texture) {
            DumpTarget target;
            target.slot = slot;
            target.texture = texture;
            if (slot < state.color_buffers.size() &&
                state.color_buffers[slot].valid) {
                const auto value = color_surface(state.color_buffers[slot].args[0]);
                target.image = value.image;
                target.format = value.format;
            }
            group.targets.push_back(target);
        };
        add(0, output);
        for (size_t i = 0; i < mrt.size(); ++i) {
            add(static_cast<unsigned>(i + 1), mrt[i]);
        }
        if (raster != nullptr && raster->depth.handle != nullptr) {
            group.depth = raster->depth;
            if (state.depth_buffer_address != 0) {
                group.depth_image = surface(state.depth_buffer_address).image;
            }
        }
        if (group.files && !group.range && dump_pending_.valid &&
            dump_flush_needed(DumpEvent::draw, true, dump_pending_.same_set(group), false)) {
            target_dump_flush();
        }
        if (target_dump_pre() && (group.range || group.probe)) {
            // deferred fast clears of these targets are applied first, so
            // "pre" is what this draw will really see
            for (const auto& t : group.targets) {
                if (t.slot < state.color_buffers.size() && state.color_buffers[t.slot].valid &&
                    gpu_copy_on_) {
                    flush_gpu_clear(target_key(color_surface(state.color_buffers[t.slot].args[0])));
                }
            }
            if (group.probe) {
                target_probe(group, true);
            }
            if (group.range) {
                target_dump_write(group, true);
            }
        }
        return true;
    }

    void target_dump_end(const Gx2State& state, TargetDumpGroup& group) {
        group.last_draw = state.draw_count;
        if (group.probe) {
            target_probe(group, false);
        }
        if (!group.files) {
            return;
        }
        if (group.range) {
            target_dump_write(group, false);
            return;
        }
        dump_pending_ = group;
    }

    void target_dump_flush() {
        if (dump_pending_.valid) {
            const auto group = std::exchange(dump_pending_, TargetDumpGroup{});
            target_dump_write(group, false);
        }
    }

    // GPU-affecting event other than a draw (clear, surface/depth copy, scan
    // copy, swap): a pending group is written before the event changes it.
    void target_dump_event(DumpEvent event) {
        if (dump_flush_needed(event, dump_pending_.valid, true, false)) {
            target_dump_flush();
        }
    }

    // NWIIU_TARGET_PROBE: float RGBA of the probe pixels of every attached
    // colour slot (NWIIU_TARGET_PROBE_SLOTS = hex mask, default all).
    void target_probe(const TargetDumpGroup& group, bool pre) {
        static const uint32_t slot_mask = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_TARGET_PROBE_SLOTS");
            return v != nullptr ? static_cast<uint32_t>(std::strtoul(v, nullptr, 16)) : 0xFFu;
        }();
        const auto& points = *target_probe_points();
        for (const auto& target : group.targets) {
            if (((slot_mask >> target.slot) & 1u) == 0 || target.texture.handle == nullptr) {
                continue;
            }
            for (const auto& point : points) {
                try {
                    const auto& t = target.texture;
                    const ProbePoint at = clamp_probe(point, t.width, t.height);
                    const auto raw = gpu_->download_region_raw(t, at.x, at.y, 1, 1);
                    float rgba[4];
                    texel_to_float4(t.format, raw.data(), rgba);
                    std::fprintf(stderr, "%s\n",
                                 format_probe_line(group.swap, group.swap_index,
                                                   group.last_draw, target.slot, pre, point,
                                                   target.format, rgba,
                                                   group.ps).c_str());
                } catch (const std::exception& error) {
                    std::fprintf(stderr, "TPROBE c%u failed: %s\n", target.slot, error.what());
                }
            }
        }
    }

    void target_dump_write(const TargetDumpGroup& group, bool pre) {
        std::filesystem::path dir;
        if (const char* d = NWII_CACHED_GETENV("NWIIU_TARGET_DUMP_DIR")) {
            dir = d;
        } else if (const char* f = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP")) {
            dir = std::filesystem::path(f) / "targets";
        } else {
            dir = "nwiiu-targets";
        }
        std::filesystem::create_directories(dir);
        const auto save = [&](const std::string& name,
                              const std::vector<uint8_t>& rgba, uint32_t w,
                              uint32_t h) {
            const auto png = png_encode_rgba8(rgba.data(), w, h);
            std::ofstream out(dir / name, std::ios::binary);
            out.write(reinterpret_cast<const char*>(png.data()),
                      static_cast<std::streamsize>(png.size()));
        };
        // NWIIU_TARGET_DUMP_SLOTS=<hex mask>: bit i = colour slot i, bit 8 = depth
        // (default all); keeps range dumps small.
        static const uint32_t slot_mask = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_TARGET_DUMP_SLOTS");
            return v != nullptr ? static_cast<uint32_t>(std::strtoul(v, nullptr, 16))
                                : 0x1FFu;
        }();
        static const bool raw_on = mrt_active_enabled(NWII_CACHED_GETENV("NWIIU_TARGET_DUMP_RAW"));
        for (const auto& target : group.targets) {
            if (((slot_mask >> target.slot) & 1u) == 0) {
                continue;
            }
            try {
                const auto& t = target.texture;
                const auto raw = gpu_->download_raw(t);
                DumpStats stats;
                const auto rgba = dump_rgba8(
                    t.format, WiiUGpu::texel_bytes(t.format), raw.data(),
                    static_cast<size_t>(t.width) * t.height, &stats);
                const auto name = group.range
                    ? dump_file_name_indexed("t", group.swap, group.swap_index, target.slot,
                                             target.image, target.format, pre)
                    : dump_file_name("t", group.swap, group.last_draw, target.slot,
                                     target.image, target.format);
                save(name, rgba, t.width, t.height);
                if (raw_on) {
                    std::ofstream rawout(dir / (name + ".raw"), std::ios::binary);
                    rawout.write(reinterpret_cast<const char*>(raw.data()),
                                 static_cast<std::streamsize>(raw.size()));
                }
                std::fprintf(stderr,
                             "TDUMP swap=%llu i=%llu draw=%llu%s c%u %08X fmt=%X %ux%u "
                             "min=%g,%g,%g,%g max=%g,%g,%g,%g mean=%.4g,%.4g,%.4g,%.4g "
                             "nonfinite=%llu zero=%llu neg=%llu file=%s\n",
                             static_cast<unsigned long long>(group.swap),
                             static_cast<unsigned long long>(group.swap_index),
                             static_cast<unsigned long long>(group.last_draw),
                             pre ? " pre" : "",
                             target.slot, target.image, target.format, t.width,
                             t.height, stats.min[0], stats.min[1], stats.min[2],
                             stats.min[3], stats.max[0], stats.max[1],
                             stats.max[2], stats.max[3], stats.mean[0],
                             stats.mean[1], stats.mean[2], stats.mean[3],
                             static_cast<unsigned long long>(stats.nonfinite),
                             static_cast<unsigned long long>(stats.zero_texels),
                             static_cast<unsigned long long>(stats.negative_texels),
                             name.c_str());
            } catch (const std::exception& error) {
                std::fprintf(stderr, "TDUMP c%u failed: %s\n", target.slot,
                             error.what());
            }
        }
        if (group.depth.handle != nullptr && (slot_mask & 0x100u) != 0) {
            try {
                // pm-silhouette NWIIU_TARGET_DUMP_DEPTH_BITS=1: exact float depth
                // (<name>.f32 next to the PNG, little-endian floats, row-major).
                static const bool depth_bits =
                    mrt_active_enabled(NWII_CACHED_GETENV("NWIIU_TARGET_DUMP_DEPTH_BITS"));
                static const LatteTranslation view = depth_bits
                                                         ? latte_depth_bits_view_translation()
                                                         : latte_depth_view_translation();
                auto scratch = gpu_->create_target(group.depth.width,
                                                   group.depth.height);
                WiiUGpu::Raster raster;
                raster.key = (uint64_t{1} << 63) | (uint64_t{0xF} << 34);
                const std::tuple<uint32_t, uint32_t, uint32_t> key{0xD0D0D0D0u,
                                                                   0xD0D0D0D1u, 0u};
                const std::array<uint32_t, 4> zero{};
                const std::array<uint32_t, 3> indices{0, 1, 2};
                const std::array<WiiUGpu::Texture, 1> sampled{group.depth};
                gpu_->draw(key, view, scratch,
                           std::span<const WiiUGpu::VertexStream>{}, indices,
                           zero, zero, std::span<const WiiUGpu::Texture>{},
                           sampled, {}, &raster);
                auto view_pixels = gpu_->download(scratch);
                const size_t texels = static_cast<size_t>(scratch.width) * scratch.height;
                std::vector<float> exact;
                if (depth_bits) {
                    exact = depth_bits_to_floats(view_pixels.data(), texels);
                    view_pixels = depth_floats_to_view(exact);
                }
                float range[2];
                const auto grey = depth_to_grey(view_pixels.data(), texels, range);
                const auto name = group.range
                    ? dump_file_name_indexed("d", group.swap, group.swap_index, 0,
                                             group.depth_image, 0, pre)
                    : dump_file_name("d", group.swap, group.last_draw,
                                     0, group.depth_image, 0);
                if (depth_bits) {
                    std::ofstream f32(dir / (name + ".f32"), std::ios::binary);
                    f32.write(reinterpret_cast<const char*>(exact.data()),
                              static_cast<std::streamsize>(exact.size() * sizeof(float)));
                }
                save(name, grey, scratch.width, scratch.height);
                gpu_->release(scratch);
                std::fprintf(stderr,
                             "TDUMP swap=%llu draw=%llu depth %08X %ux%u "
                             "min=%g max=%g file=%s\n",
                             static_cast<unsigned long long>(group.swap),
                             static_cast<unsigned long long>(group.last_draw),
                             group.depth_image, group.depth.width,
                             group.depth.height, range[0], range[1], name.c_str());
            } catch (const std::exception& error) {
                std::fprintf(stderr, "TDUMP depth failed: %s\n", error.what());
            }
        }
    }

    // ---- pmfix3 NWIIU_DRAW_INPUT_DUMP ---------------------------------------
    // One JSON line per matching draw with everything the draw reads from guest
    // memory: state words, raw bytes of every referenced uniform block, the
    // sampled textures (descriptor fields + FNV-1a-64 of the first 16 KiB of the
    // raw image and of the whole image), vertex buffers and indices (hash of up
    // to 64 KiB). Same fields as the local Cemu-side hook, so the two can be
    // compared per draw index (tools/cmp_inputs.py).
    static const std::optional<TargetDumpList>& draw_input_list() {
        static const std::optional<TargetDumpList> list = [] {
            const char* text = NWII_CACHED_GETENV("NWIIU_DRAW_INPUT_DUMP");
            auto parsed = parse_target_dump_list(text);
            if (text != nullptr && !parsed) {
                std::fprintf(stderr, "INPUTDUMP bad NWIIU_DRAW_INPUT_DUMP=%s (ignored)\n", text);
            }
            return parsed;
        }();
        return list;
    }

    std::string hash_guest_range(uint32_t address, uint32_t size, uint32_t cap) {
        const uint32_t n = std::min(size, cap);
        if (address == 0 || n == 0) {
            return hex64(0);
        }
        try {
            std::vector<uint8_t> bytes(n);
            mem_.read_bytes(address, bytes, 0);
            return hex64(fnv1a64(bytes.data(), bytes.size()));
        } catch (const std::exception&) {
            return "unreadable";
        }
    }

    void draw_input_dump(const Gx2State& state, const LatteTranslation& translated) {
        const auto& list = draw_input_list();
        if (!list) {
            return;
        }
        const uint64_t index = swap_draw_index(state);
        if (list->match(swap_count_, state.draw_count, index) == nullptr) {
            return;
        }
        std::filesystem::path dir;
        if (const char* d = NWII_CACHED_GETENV("NWIIU_DRAW_INPUT_DUMP_DIR")) {
            dir = d;
        } else if (const char* f = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP")) {
            dir = std::filesystem::path(f) / "inputs";
        } else {
            dir = "nwiiu-inputs";
        }
        std::filesystem::create_directories(dir);
        char head[512];
        std::snprintf(head, sizeof(head),
                      "{\"swap\":%llu,\"i\":%llu,\"d\":%llu,\"mode\":%u,\"count\":%u,"
                      "\"ps\":\"%08X\",\"vs\":\"%08X\",\"regs\":{\"cb_color_control\":\"%08X\","
                      "\"cb_target_mask\":\"%08X\",\"cb_blend\":[",
                      static_cast<unsigned long long>(swap_count_),
                      static_cast<unsigned long long>(index),
                      static_cast<unsigned long long>(state.draw_count),
                      state.last_draw.mode, state.last_draw.count,
                      state.pixel_shader_address, state.vertex_shader_address,
                      state.cb_color_control, state.cb_target_mask);
        std::string line = head;
        for (unsigned i = 0; i < 8; ++i) {
            char w[16];
            const uint32_t word = ((state.cb_blend_set >> i) & 1u) != 0
                                      ? state.cb_blend_words[i]
                                      : (i == 0 ? state.cb_blend0_control : 0u);
            std::snprintf(w, sizeof(w), "%s\"%08X\"", i ? "," : "", word);
            line += w;
        }
        line += "]}";
        const auto blocks_json = [&](const char* name,
                                     const std::vector<LatteUniformBlockRef>& refs,
                                     const std::array<Gx2UniformBlockState, 16>* blocks) {
            (void)blocks;
            line += std::string(",\"") + name + "\":[";
            std::set<uint32_t> seen;
            bool first = true;
            const auto& table = std::string(name) == "vub" ? state.vertex_uniform_blocks
                                                           : state.pixel_uniform_blocks;
            for (const auto& ref : refs) {
                if (ref.block >= table.size() || !table[ref.block].valid ||
                    !seen.insert(ref.block).second) {
                    continue;
                }
                const auto& b = table[ref.block];
                const uint32_t n = std::min<uint32_t>(b.size, 4096);
                std::string hex;
                try {
                    std::vector<uint8_t> bytes(n);
                    mem_.read_bytes(b.address, bytes, 0);
                    hex = hex_bytes(bytes.data(), bytes.size());
                } catch (const std::exception&) {
                    hex = "unreadable";
                }
                char part[96];
                std::snprintf(part, sizeof(part), "%s{\"b\":%u,\"addr\":\"%08X\",\"size\":%u,\"hex\":\"",
                              first ? "" : ",", ref.block, b.address, b.size);
                line += part;
                line += hex + "\"}";
                first = false;
            }
            line += "]";
        };
        blocks_json("vub", translated.vertex_uniform_blocks, nullptr);
        blocks_json("pub", translated.fragment_uniform_blocks, nullptr);
        const auto tex_json = [&](const char* name, const std::vector<uint32_t>& slots,
                                  const auto& addresses, const auto* samplers) {
            line += std::string(",\"") + name + "\":[";
            bool first = true;
            for (const uint32_t slot : slots) {
                if (slot >= addresses.size() || addresses[slot] == 0) {
                    continue;
                }
                const auto t = surface(addresses[slot]);
                char part[320];
                std::snprintf(part, sizeof(part),
                              "%s{\"slot\":%u,\"addr\":\"%08X\",\"w\":%u,\"h\":%u,"
                              "\"fmt\":\"%X\",\"tm\":%u,\"size\":%u,\"comp\":\"%08X\",",
                              first ? "" : ",", slot, t.image, t.width, t.height, t.format,
                              t.mode, t.image_size, t.component_map);
                line += part;
                if (samplers != nullptr && slot < samplers->size() && (*samplers)[slot] != 0) {
                    std::snprintf(part, sizeof(part), "\"smp\":[\"%08X\",\"%08X\",\"%08X\"],",
                                  mem_.read32((*samplers)[slot], 0),
                                  mem_.read32((*samplers)[slot] + 4, 0),
                                  mem_.read32((*samplers)[slot] + 8, 0));
                    line += part;
                }
                if (NWII_CACHED_GETENV("NWIIU_DRAW_INPUT_DUMP_TEX") != nullptr &&
                    dumped_.insert("tex" + std::to_string(t.image) + "_" + std::to_string(t.format)).second) {
                    // decoded RGBA8 of the sampled texture (our decoder), once per image
                    try {
                        const auto rgba = decoded_pixels(t);
                        const auto png = png_encode_rgba8(rgba.data(), t.width, t.height);
                        char tn[64];
                        std::snprintf(tn, sizeof(tn), "tex_%08X_%X.png", t.image, t.format);
                        std::ofstream(dir / tn, std::ios::binary)
                            .write(reinterpret_cast<const char*>(png.data()),
                                   static_cast<std::streamsize>(png.size()));
                    } catch (const std::exception& error) {
                        std::fprintf(stderr, "INPUTDUMP tex %08X failed: %s\n", t.image, error.what());
                    }
                }
                line += "\"hash16k\":\"" + hash_guest_range(t.image, t.image_size, 16384) +
                        "\",\"hash\":\"" + hash_guest_range(t.image, t.image_size, 0x1000000u) +
                        "\"}";
                first = false;
            }
            line += "]";
        };
        tex_json("tex_ps", translated.ps_sampler_slots, state.pixel_texture_addresses,
                 &state.pixel_sampler_addresses);
        tex_json("tex_vs", translated.vs_sampler_slots, state.vertex_texture_addresses,
                 static_cast<const std::array<uint32_t, 18>*>(nullptr));
        line += ",\"vtx\":[";
        {
            bool first = true;
            for (size_t i = 0; i < state.attribute_buffers.size(); ++i) {
                const auto& b = state.attribute_buffers[i];
                if (!b.valid) {
                    continue;
                }
                char part[160];
                std::snprintf(part, sizeof(part),
                              "%s{\"i\":%zu,\"addr\":\"%08X\",\"size\":%u,\"stride\":%u,\"hash\":\"",
                              first ? "" : ",", i, b.address, b.size, b.stride);
                line += part + hash_guest_range(b.address, b.size, 65536) + "\"";
                // tphd-ingame NWIIU_DRAW_INPUT_DUMP_VTX=<n>: the first n vertices
                // (n * stride bytes, at most 8 KiB) of every bound buffer, so a
                // vertex shader can be replayed offline with real inputs.
                static const uint32_t head_vertices = [] {
                    const char* v = NWII_CACHED_GETENV("NWIIU_DRAW_INPUT_DUMP_VTX");
                    return v != nullptr ? static_cast<uint32_t>(std::strtoul(v, nullptr, 10)) : 0u;
                }();
                if (head_vertices != 0 && b.size > 512 && b.stride != 0) {
                    const uint32_t n = std::min<uint32_t>(
                        {b.size, head_vertices * b.stride, 8192u});
                    try {
                        std::vector<uint8_t> bytes(n);
                        mem_.read_bytes(b.address, bytes, 0);
                        line += ",\"head\":\"" + hex_bytes(bytes.data(), bytes.size()) + "\"";
                    } catch (const std::exception&) {
                    }
                }
                if (b.size <= 512 && b.size != 0) {  // small (dynamic) buffers: raw bytes
                    try {
                        std::vector<uint8_t> bytes(b.size);
                        mem_.read_bytes(b.address, bytes, 0);
                        line += ",\"hex\":\"" + hex_bytes(bytes.data(), bytes.size()) + "\"";
                    } catch (const std::exception&) {
                    }
                }
                line += "}";
                first = false;
            }
        }
        line += "]";
        // yoshiroll2 (runtime/draw_input_extra.h): fetch shader + its inputs (cached translation
        // vs parsed live), vertex fetch blocks, stream-out state.
        try {
            const auto owned = read_shader_input(state);
            line += ",\"fs\":" + inputextra::fetch_shader_json(
                                     state.fetch_shader_address,
                                     static_cast<uint32_t>(owned.fs.size()),
                                     fnv1a64(owned.fs.data(), owned.fs.size()));
            line += ",\"fetch\":" + inputextra::inputs_json(translated.vertex_inputs);
            try {
                line += ",\"fetch_live\":" +
                        inputextra::inputs_json(latte_vertex_inputs(owned.fs, owned.vs_regs));
            } catch (const std::exception&) {
                line += ",\"fetch_live\":\"error\"";
            }
        } catch (const std::exception&) {
            line += ",\"fs\":\"unreadable\"";
        }
        {
            std::vector<inputextra::FetchBlockInfo> fbs;
            const uint32_t vectors = latte_fetch_block_vectors(translated.vertex_fetch_blocks.size());
            for (const uint32_t block : translated.vertex_fetch_blocks) {
                inputextra::FetchBlockInfo fb{};
                fb.block = block;
                if (block < state.vertex_uniform_blocks.size() &&
                    state.vertex_uniform_blocks[block].valid) {
                    const auto& b = state.vertex_uniform_blocks[block];
                    fb.valid = true;
                    fb.address = b.address;
                    fb.size = b.size;
                    fb.copied_vectors = std::min<uint32_t>(b.size / 16, vectors);
                    try {
                        std::vector<uint8_t> bytes(std::min<uint32_t>(b.size, 1u << 20));
                        mem_.read_bytes(b.address, bytes, 0);
                        fb.fnv = fnv1a64(bytes.data(), bytes.size());
                    } catch (const std::exception&) {
                    }
                }
                fbs.push_back(fb);
            }
            line += ",\"vfb\":" + inputextra::fetch_blocks_json(fbs);
        }
        line += ",\"so\":" + inputextra::stream_out_json(state.stream_out);
        if (state.last_draw.indexed) {
            const uint32_t isz = state.last_draw.index_type == 0 || state.last_draw.index_type == 4 ? 2u : 4u;
            char part[160];
            std::snprintf(part, sizeof(part), ",\"idx\":{\"addr\":\"%08X\",\"count\":%u,\"hash\":\"",
                          state.last_draw.indices, state.last_draw.count);
            line += part + hash_guest_range(state.last_draw.indices,
                                            state.last_draw.count * isz, 65536) + "\"";
            if (state.last_draw.count <= 96) {
                try {
                    std::vector<uint8_t> bytes(state.last_draw.count * isz);
                    mem_.read_bytes(state.last_draw.indices, bytes, 0);
                    line += ",\"hex\":\"" + hex_bytes(bytes.data(), bytes.size()) + "\",\"isz\":" +
                            std::to_string(isz);
                } catch (const std::exception&) {
                }
            }
            line += "}";
        }
        line += "}\n";
        char name[48];
        std::snprintf(name, sizeof(name), "inputs_%llu.jsonl",
                      static_cast<unsigned long long>(swap_count_));
        std::ofstream out(dir / name, std::ios::app | std::ios::binary);
        out << line;
    }

    // ---- pmfix helpers ---------------------------------------------------
    struct SampleTag {
        uint32_t slot{};
        TexSource source{};
        uint32_t image{};
    };

    // NWIIU_VISUAL_TRACE=<lo>-<hi> is active for the current swap.
    bool visual_trace_active() const {
        const char* vt = NWII_CACHED_GETENV("NWIIU_VISUAL_TRACE");
        if (vt == nullptr) {
            return false;
        }
        static const std::pair<uint64_t, uint64_t> range = [vt] {
            char* end = nullptr;
            const uint64_t lo = std::strtoull(vt, &end, 0);
            const uint64_t hi = (end && *end == '-')
                                    ? std::strtoull(end + 1, nullptr, 0)
                                    : lo;
            return std::pair{lo, hi};
        }();
        if (swap_count_ < range.first || swap_count_ > range.second) return false;
        // Sample whole swaps so long traces retain complete producer/consumer chains.
        static const uint64_t step = []() -> uint64_t {
            const char* v = NWII_CACHED_GETENV("NWIIU_VISUAL_TRACE_STEP");
            return v ? std::max<uint64_t>(1, std::strtoull(v, nullptr, 10)) : 1;
        }();
        return (swap_count_ - range.first) % step == 0;
    }

    // Colour outputs the current pixel program exports (bit i = colour i),
    // memoised by shader content hash. Read from guest memory, not from the
    // translation: cache hits carry no program.
    uint32_t pixel_export_mask(const Gx2State& state) {
        rd32census::Scope rd32_scope(rd32census::kShader);  // nxsnapspan census tag
        if (const auto found = ps_export_masks_.find(current_shader_hash_);
            found != ps_export_masks_.end()) {
            return found->second;
        }
        const uint32_t size = mem_.read32(state.pixel_shader_address + 0xA4, 0);
        const uint32_t data = gx2_shader_address(mem_, state.pixel_shader_address, 0xA8);
        uint32_t mask = 0xFFu;  // unknown program: treat every output as exported
        if (size != 0 && size <= (1u << 20)) {
            std::vector<uint8_t> program(size);
            mem_.read_bytes(data, program, 0);
            if (latte_shader_mask_enabled()) {
                uint8_t slots[8];
                latte_color_slot_map(
                    mem_.read32(state.pixel_shader_address + 0x94, 0), slots);
                mask = latte_pixel_output_mask(program, latte_export_burst_enabled(),
                                               slots);
            } else {
                mask = latte_pixel_output_mask(program);
            }
        }
        ps_export_masks_.emplace(current_shader_hash_, mask);
        return mask;
    }

    // Last GPU write of a surface (swap, draw), for VISUAL_TRACE v2 `w=`.
    void note_gpu_write(uint32_t image, const Gx2State& state) {
        if (visual_trace_on_) {
            gpu_write_stamps_[image] = {swap_count_, state.draw_count};
        }
    }

    // Unbound hole below an active colour slot: a same-size scratch target.
    // wwhd4 NWIIU_DEPTH_ONLY_PASS: never-written colour target of a depth-only
    // pass, sized like its depth buffer (format kept: same pipeline formats).
    WiiUGpu::Texture depth_only_placeholder(uint32_t width, uint32_t height,
                                            HostFormat format) {
        const auto key = std::tuple{width, height, static_cast<uint32_t>(format)};
        auto found = depth_only_placeholders_.find(key);
        if (found == depth_only_placeholders_.end()) {
            found = depth_only_placeholders_
                        .emplace(key, [&] {
                            const auto k = rts(width, height, -1, rtscale::Usage::depth);
                            return gpu_->create_target(width, height, {}, format, k.up,
                                                       k.down);
                        }())
                        .first;
        }
        return found->second;
    }

    WiiUGpu::Texture mrt_placeholder(uint32_t width, uint32_t height, unsigned slot) {
        const auto key = std::tuple{width, height, slot};
        auto found = mrt_placeholders_.find(key);
        if (found == mrt_placeholders_.end()) {
            found = mrt_placeholders_
                        .emplace(key, [&] {
                            const auto k = rts(width, height, -1, rtscale::Usage::depth);
                            return gpu_->create_target(width, height, {},
                                                       kMrtPlaceholderFormat, k.up, k.down);
                        }())
                        .first;
        }
        return found->second;
    }

    static drawprep::DrawDesc drawprep_desc(const Gx2DrawState& d) {
        return {d.indexed, d.mode, d.count, d.index_type, d.indices, d.offset};
    }

    // pm-prepdraw stage 0 (NWIIU_PREP_DRAW=profile): key every eligible draw
    // and count what a prepared-draw cache would reuse. Reads only; changes no
    // draw. Uses real attribute-buffer addresses and the index/descriptor
    // CONTENT, never a display-list arena address.
    // Returns false when the draw is not eligible; else fills `out`.
    bool prep_draw_key(const Gx2State& state, const LatteTranslation& translated,
                       prepdraw::Digest& out) {
        const RenderMemory& m1 = s1mem();  // nxresolve1: S1 reads the resolving command's memory
        auto& st = prep_draw_.stats();
        ++st.draws;
        const auto& d = state.last_draw;
        prepdraw::Eligibility e;
        e.translated = true;
        e.rect_constant_index = d.mode == 0x13 && uses_constant_indexed_rect_shader(translated);
        e.instances = d.instances == 0 ? 1 : d.instances;
        e.indexed = d.indexed;
        const auto& rates = fetch_rates(state);
        for (const auto& input : translated.vertex_inputs) {
            e.instance_rate_input |= instance_rate_input(rates, input.semantic);
        }
        const uint32_t index_size = d.index_type == 0 || d.index_type == 4 ? 2u : 4u;
        // Reject instanced/rect draws before reading any index data.
        e.index_span_flat = d.count != 0;
        if (!prepdraw::eligible(e)) {
            st.no_rect += e.rect_constant_index;
            st.no_instance += e.instance_rate_input || e.instances > 1;
            st.no_span += e.indexed && !e.index_span_flat;
            return false;
        }
        prepdraw::KeyBuilder k;
        k.word(0x50D0'0001ull ^ (uint64_t{vtx_int_on_} << 8) ^
               (uint64_t{instance_fetch_on()} << 9) ^ (uint64_t{instancing_on()} << 10));
        k.word(current_shader_hash_);
        k.word((uint64_t{d.indexed} << 63) ^ (uint64_t{d.mode} << 32) ^ d.count);
        k.word((uint64_t{d.index_type} << 32) ^ d.offset);
        k.word(e.instances);
        if (uint64_t sw = 0; specialstate::prep_key_word(special_state_on_, state.special_flags, sw)) {
            k.word(sw);  // yoshicolour: a reused plan never crosses a special-state change
        }
        if (d.indexed && index_memo_mode_ != prepdraw::MemoMode::Off &&
            prepdraw::fast_index_hash_enabled()) {
            // nucp S1 NWIIU_PREP_INDEX_MEMO: same key words, digest memoised per swap.
            const uint64_t isz = uint64_t{d.count} * index_size;
            index_memo_.swap(swap_count_);
            const prepdraw::IndexDigest* memo = index_memo_.find(d.indices, isz);
            if (memo != nullptr && index_memo_mode_ == prepdraw::MemoMode::On) {
                prepdraw::add_index_digest(k, static_cast<size_t>(isz), *memo);
                cpprof::count(cpprof::IndexMemoHits);
            } else {
                prepdraw::IndexDigest fresh;
                size_t fresh_size = 0;
                const bool available = prepdraw::with_index_bytes(
                    m1, d.indices, isz, prep_index_view_on_, prep_draw_index_copy_,
                    st.index_copied, [&](const uint8_t* bytes, size_t size) {
                        fresh = prepdraw::index_digest(bytes, size);
                        fresh_size = size;
                    });
                if (!available) {
                    ++st.no_span;
                    return false;
                }
                if (memo != nullptr) {
                    const bool same = *memo == fresh;
                    index_memo_.note_verify(same);
                    if (!same && index_memo_.stats().mismatched <= 16) {
                        std::fprintf(stderr,
                                     "PREP-INDEX-MEMO-MISMATCH swap=%llu draw#=%llu addr=%08X bytes=%llu\n",
                                     static_cast<unsigned long long>(swap_count_),
                                     static_cast<unsigned long long>(state.draw_count), d.indices,
                                     static_cast<unsigned long long>(isz));
                    }
                    if (!same) index_memo_.put(d.indices, isz, fresh);
                } else {
                    index_memo_.put(d.indices, isz, fresh);
                }
                prepdraw::add_index_digest(k, fresh_size, fresh);
            }
        } else if (d.indexed) {
            const bool available = prepdraw::with_index_bytes(
                m1, d.indices, uint64_t{d.count} * index_size, prep_index_view_on_,
                prep_draw_index_copy_, st.index_copied,
                [&](const uint8_t* bytes, size_t size) {
                    if (prepdraw::fast_index_hash_enabled()) prepdraw::add_index_hash(k, bytes, size);
                    else k.bytes(bytes, size);
                });
            if (!available) {
                ++st.no_span;
                return false;
            }
        }
        ++st.eligible;
        for (const auto& input : translated.vertex_inputs) {
            if (input.buffer >= state.attribute_buffers.size()) return false;
            const auto& b = state.attribute_buffers[input.buffer];
            k.word((uint64_t{b.valid} << 63) ^ (uint64_t{input.buffer} << 56) ^ b.address);
            k.word((uint64_t{b.size} << 32) ^ b.stride);
        }
        const auto tex = [&](uint32_t descriptor) {
            if (descriptor == 0) {
                k.word(0);
                return;
            }
            for (const uint32_t off : {0x04u, 0x08u, 0x14u, 0x24u, 0x84u}) {
                k.word(m1.read32(descriptor + off, 0));
            }
        };
        for (const uint32_t slot : translated.vs_sampler_slots) {
            tex(slot < state.vertex_texture_addresses.size() ? state.vertex_texture_addresses[slot] : 0);
        }
        for (const uint32_t slot : translated.ps_sampler_slots) {
            tex(slot < state.pixel_texture_addresses.size() ? state.pixel_texture_addresses[slot] : 0);
        }
        out = k.digest();
        return true;
    }
    void prep_draw_profile(const Gx2State& state, const LatteTranslation& translated) {
        prepdraw::Digest d;
        if (prep_draw_key(state, translated, d)) prep_draw_.probe(d, swap_count_);
    }

    // pm-prepdraw stage 1: one prepared record = the decoded geometry of a draw
    // (stream views + rebased triangle list) and the source spans it was
    // decoded from. Never uniforms, targets or state.
    struct PrepRecord {
        bool built{};
        uint64_t serial{};  // nxdrawpkt slot 3: unique per build (a packet's record is still this one)
        uint8_t stale{};
        uint32_t max_index{}, range_first{};
        std::vector<WiiUGpu::VertexStream> streams;  // view set, data empty
        std::shared_ptr<const std::vector<uint32_t>> indices;
        std::vector<std::pair<drawprep::StreamKey, uint64_t>> spans;
        size_t bytes{};
    };
    // Reuse is supported in one configuration only (design 3.1); diagnostics
    // keep the legacy path. Decided once, one log line.
    bool prep_reuse_allowed() {
        static const bool ok = [this] {
            const char* why = nullptr;
            if (snapshot_async()) why = "async render";
            else if (!vtx_range_on_ || !vtx_cache_on_ || !vtx_cache_fast_on_ || !shader_memo_on_)
                why = "needs VTX_RANGE + VTX_CACHE + VTX_CACHE_FAST + SHADER_MEMO";
            // prep_draw_key rejects both multi-instance draws and any
            // instance-rate input before lookup. Ordinary draws still reuse.
            else {
                for (const char* k : {"NWIIU_VISUAL_TRACE", "NWIIU_GPU_DRAW_TRACE", "NWIIU_RENDER_TRACE",
                                      "NWIIU_TARGET_DUMP", "NWIIU_DRAW_INPUT_DUMP", "NWIIU_VTX_CACHE_VERIFY",
                                      "NWIIU_RECT_DUMP", "NWIIU_FRAG_DUMP"}) {
                    if (std::getenv(k) != nullptr) { why = k; break; }
                }
            }
            if (why != nullptr) std::fprintf(stderr, "PREP-DRAW disabled: %s\n", why);
            else std::fprintf(stderr, "PREP-DRAW reuse mode=%s budget_mb=%zu\n",
                              prep_draw_mode_ == prepdraw::Mode::Verify ? "verify" : "1",
                              prep_draw_budget_ >> 20);
            return why == nullptr;
        }();
        return ok;
    }
    bool prep_spans_current(const PrepRecord& r) {
        const RenderMemory& m1 = s1mem();  // nxresolve1: S1 reads the resolving command's memory
        for (const auto& [key, sig] : r.spans) {
            const bool fresh = stream_cache_.is_dynamic(key);
            if (stream_cache_.span_signature(m1, key, swap_count_, fresh) != sig) return false;
        }
        return true;
    }
    // pm-prepdraw stage 1 lookup of one draw: content key, blacklist, table probe, span check (a stale record is
    // dropped and rebuilt by this draw). rec = a current record to reuse; build = build one after the draw.
    struct PrepLookup {
        PrepRecord* rec{};
        prepdraw::Table<PrepRecord>::Entry* entry{};
        bool build{};
        bool operator==(const PrepLookup&) const = default;
    };
    PrepLookup prep_lookup(const Gx2State& state, const LatteTranslation& translated) {
        rd32census::Scope rd32_scope(rd32census::kVertex);  // nxsnapspan census tag
        PrepLookup out;
        auto& st = prep_draw_.stats();
        prepdraw::Digest prep_digest;
        if (prep_draw_key(state, translated, prep_digest) &&
            prep_blacklist_.count(prep_digest.a ^ prep_digest.b) == 0) {
            prepdraw::Table<PrepRecord>::Entry* entry = nullptr;
            const auto probe = prep_draw_.probe(prep_digest, swap_count_, &entry);
            out.entry = entry;
            if (entry != nullptr && entry->payload.built) {
                if (prep_spans_current(entry->payload)) {
                    out.rec = &entry->payload;
                } else {
                    ++st.stale;
                    const uint64_t tag = prep_digest.a ^ prep_digest.b;
                    // nxrendergrow: the stale counters were never cleared.
                    if (rbound::mode() != rbound::Mode::Off && prep_stale_counts_.count(tag) == 0 &&
                        rbound::cap_reset(prep_stale_counts_, rbound::kStaleCountCap,
                                          rbound::mode() == rbound::Mode::Verify))
                        ++rbound_stale_resets_;
                    if (++prep_stale_counts_[tag] >= 3) {
                        if (prep_blacklist_.size() >= 4096) prep_blacklist_.clear();
                        prep_blacklist_.insert(tag);
                        ++prep_blacklist_epoch_;  // nxdrawpkt slot 3
                    }
                    prep_draw_bytes_ -= entry->payload.bytes;
                    entry->payload = PrepRecord{};  // rebuilt below from the legacy path
                    out.build = true;
                }
            } else if (entry != nullptr && probe != decltype(probe)::Miss) {
                out.build = prep_draw_bytes_ < prep_draw_budget_;
            }
        }
        return out;
    }

    // NWIIU_PREP_STATS=1: one stderr line per 150 swaps with the B gates'
    // counters (decoded vs legacy vertex counts, memo/cache hit rates).
    void prep_stats_tick(const Gx2State&) {
        ++prep_draws_;
        if (swap_count_ - prep_stats_swap_ < 150 ||
            NWII_CACHED_GETENV("NWIIU_PREP_STATS") == nullptr) {
            return;
        }
        prep_stats_swap_ = swap_count_;
        const auto& c = stream_cache_.stats();
        const auto& m = shader_memo_.stats();
        std::fprintf(
            stderr,
            "PREP-STATS swap=%llu draws=%llu fallback=%llu verts_decoded=%llu "
            "verts_legacy=%llu cache_hit=%llu cache_miss=%llu cache_stale=%llu "
            "cache_entries=%zu cache_bytes=%zu memo_hit=%llu memo_rehash=%llu "
            "memo_inval=%llu cache_inval=%llu cache_evict=%llu unbounded_inv=%llu "
            "span_hash=%llu span_memo=%llu ms_shader_hash=%.1f ms_stream_prep=%.1f\n",
            static_cast<unsigned long long>(swap_count_),
            static_cast<unsigned long long>(prep_draws_),
            static_cast<unsigned long long>(prep_fallback_draws_),
            static_cast<unsigned long long>(prep_verts_decoded_),
            static_cast<unsigned long long>(prep_verts_legacy_),
            static_cast<unsigned long long>(c.hits),
            static_cast<unsigned long long>(c.misses),
            static_cast<unsigned long long>(c.stale), stream_cache_.size(),
            stream_cache_.bytes(), static_cast<unsigned long long>(m.hits),
            static_cast<unsigned long long>(m.rehashes),
            static_cast<unsigned long long>(m.invalidated),
            static_cast<unsigned long long>(c.invalidated),
            static_cast<unsigned long long>(c.evicted),
            static_cast<unsigned long long>(prep_unbounded_invalidates_),
            static_cast<unsigned long long>(c.span_hashes),
            static_cast<unsigned long long>(c.span_memo_hits),
            prep_ns_shader_ / 1e6, prep_ns_streams_ / 1e6);
    }

    // GX2Invalidate calls since the last draw -> memo / cache invalidation by
    // range (shader bit -> memo, attribute bit -> stream cache).
    void prep_drain_invalidates(const Gx2State& state) {
        if (!shader_memo_on_ && !vtx_cache_on_) {
            return;
        }
        if (prep_stats_on_ && prep_inv_logged_ < 80 &&
            prep_seen_invalidates_ != state.invalidate_seq) {
            for (uint64_t i = prep_seen_invalidates_;
                 i < state.invalidate_seq && prep_inv_logged_ < 80; ++i) {
                const auto& r = state.invalidate_ring[i % state.invalidate_ring.size()];
                if (swap_count_ >= 4460) {
                    std::fprintf(stderr, "PREP-INV swap=%llu draw=%llu mode=%X buf=%08X size=%X\n",
                                 static_cast<unsigned long long>(swap_count_),
                                 static_cast<unsigned long long>(state.draw_count),
                                 r.mode, r.buffer, r.size);
                    ++prep_inv_logged_;
                }
            }
        }
        drawprep::drain_invalidates(
            prep_seen_invalidates_, state.invalidate_seq,
            state.invalidate_ring,
            [&](uint32_t mode, uint32_t begin, uint32_t end) {
                if ((mode & 0x8u) != 0) {
                    shader_memo_.invalidate_range(begin, end);
                    ++shader_memo_gen_;  // nxrender R4
                }
                if ((mode & 0x1u) != 0) {
                    stream_cache_.invalidate_range(begin, end);
                    index_memo_.invalidate_range(begin, end);
                }
            },
            [&](uint32_t mode) {
                if ((mode & 0x8u) != 0) {
                    shader_memo_.invalidate_all();
                    ++shader_memo_gen_;  // nxrender R4
                }
                if ((mode & 0x1u) != 0) {
                    stream_cache_.invalidate_all();
                    index_memo_.invalidate_all();
                }
            },
            [&](uint32_t mode) {
                if ((mode & 0x9u) != 0) {
                    ++prep_unbounded_invalidates_;
                }
                if ((mode & 0x1u) != 0) index_memo_.invalidate_all();
            });
    }

    // pmspeed: in-memory translation memo size. Default 512 (legacy). Color
    // Splash draws ~500+ distinct programs per frame; over the cap every draw
    // re-reads its translation from the disk cache (10 % of the main thread).
    // NWIIU_TRANSLATION_CAP=<n> raises it (default off = 512).
    static size_t translation_cap() {
        static const size_t cap = [] {
            return drawprep::parse_translation_cap(
                NWII_CACHED_GETENV("NWIIU_TRANSLATION_CAP"));
        }();
        return cap;
    }

    const LatteTranslation& cached_shader(const Gx2State& state) {
        prep_drain_invalidates(state);
        const uint64_t content = shader_content_hash(state);
        current_shader_hash_ = content;
        const auto key = std::tuple{
            state.vertex_shader_address, state.pixel_shader_address,
            state.fetch_shader_address, content};
        return *drawprep::memo_get_capped(
            shader_translations_, key, translation_cap(), uncached_shader_,
            [&]() -> SharedTranslation {
                framecost::Scope miss_cost(framecost::XlateMiss);
                // pmspike NWIIU_SHADER_CONTENT_MEMO=1: the same shader bytes
                // at new descriptor addresses (scene loads) reuse the
                // translation instead of a disk-cache load / translate. The
                // content hash covers both programs' registers and bytes, the
                // fetch shader and the cube mask = everything translate reads.
                // The memo shares the stored translation (csshaderlist task 4).
                if (shader_content_memo_on()) {
                    const bool stored = shader_content_memo_.count(content) != 0;
                    const auto t = drawprep::content_memo_get_shared(
                        shader_content_memo_, content, kShaderContentMemoCap,
                        [&] {
                            framecost::Scope disk_cost(framecost::XlateDisk);
                            return translate_shader(state);
                        });
                    // NWIIU_SHADER_CONTENT_MEMO_VERIFY=1: every memo hit is
                    // translated again and compared field by field.
                    static const bool verify =
                        NWII_CACHED_GETENV("NWIIU_SHADER_CONTENT_MEMO_VERIFY") != nullptr;
                    if (verify && stored) {
                        static uint64_t checked = 0, bad = 0;
                        const auto fresh = translate_shader(state);
                        const bool same = fresh == *t;
                        const int spirv_same = fresh.vertex_spirv == t->vertex_spirv &&
                                               fresh.fragment_spirv == t->fragment_spirv;
                        // bit per differing field (declaration order of LatteTranslation)
                        const unsigned diff =
                            (fresh.vertex_spirv != t->vertex_spirv) << 0 |
                            (fresh.fragment_spirv != t->fragment_spirv) << 1 |
                            (fresh.vertex_inputs != t->vertex_inputs) << 2 |
                            (fresh.vs_sampler_slots != t->vs_sampler_slots) << 3 |
                            (fresh.ps_sampler_slots != t->ps_sampler_slots) << 4 |
                            (fresh.vertex_uniform_blocks != t->vertex_uniform_blocks) << 5 |
                            (fresh.fragment_uniform_blocks != t->fragment_uniform_blocks) << 6 |
                            (fresh.vertex_fetch_blocks != t->vertex_fetch_blocks) << 7 |
                            (fresh.fragment_fetch_blocks != t->fragment_fetch_blocks) << 8 |
                            (fresh.cache_key != t->cache_key) << 9 |
                            (fresh.vertex_glsl != t->vertex_glsl) << 10 |
                            (fresh.fragment_glsl != t->fragment_glsl) << 11;
                        ++checked;
                        bad += !same;
                        if (!same || (checked & (checked - 1)) == 0) {
                            std::fprintf(stderr,
                                         "SHADER-CMEMO-VERIFY checked=%llu mismatched=%llu "
                                         "vs=%08X ps=%08X fs=%08X same=%d spirv_same=%d diff=%03X\n",
                                         static_cast<unsigned long long>(checked),
                                         static_cast<unsigned long long>(bad),
                                         state.vertex_shader_address, state.pixel_shader_address,
                                         state.fetch_shader_address, same ? 1 : 0, spirv_same, diff);
                        }
                    }
                    return t;
                }
                framecost::Scope disk_cost(framecost::XlateDisk);
                return translate_shader_memo(state);
            });
    }
    // ---- nxshcache: disk memo (disk_memo.h), render thread ----------------------------------------------------
    // The stored translation of `owned` like ShaderCache::load_hit (+ lean_translation), but a key already loaded
    // (or adopted) is answered from memory and a key the disk does not have is not probed again.
    std::shared_ptr<const LatteTranslation> memo_load_hit(const OwnedShaderInput& owned, shcache::ShaderCache& cache) {
        const auto in = owned.view();
        const shcache::ShaderKey key = cache.key_of(in);
        const diskmemo::Key mk{key.lo, key.hi};
        const auto load = [&](const diskmemo::Key&) -> std::shared_ptr<const LatteTranslation> {
            disk_census_.note_load(mk);
            LatteTranslation t;
            if (cache.disk().load(key, t) != shcache::ShaderDiskCache::Load::hit) return nullptr;
            lean_translation(t);
            return std::make_shared<const LatteTranslation>(std::move(t));
        };
        return disk_memo_on_ ? disk_memo_.get_or_load(mk, load) : load(mk);
    }
    // Sync path (cached_shader without the content memo): a key in the disk memo skips translate_shader's disk load.
    std::shared_ptr<const LatteTranslation> translate_shader_memo(const Gx2State& state) {
        auto* cache = shcache::ShaderCache::instance();
        if (!disk_memo_on_ || cache == nullptr) {
            return std::make_shared<const LatteTranslation>(translate_shader(state));
        }
        const auto owned = read_shader_input(state);
        const shcache::ShaderKey key = cache->key_of(owned.view());
        if (auto hit = disk_memo_.find({key.lo, key.hi})) return hit;
        disk_census_.note_load({key.lo, key.hi});
        auto t = std::make_shared<const LatteTranslation>(translate_shader(state));
        disk_memo_remember(t);
        return t;
    }
    void disk_memo_remember(const std::shared_ptr<const LatteTranslation>& t) {
        if (disk_memo_on_ && t != nullptr) disk_memo_.remember({t->cache_key[0], t->cache_key[1]}, t);
    }
    // One "shdisk:" line per 300 swaps: disk-cache reads made by this (render) thread per frame, the memo's
    // answers, and the most repeated keys of the period (a key read twice = a cache that does not hold).
    void disk_memo_report() {
        const auto now = shcache::thread_disk_reads();
        const auto& m = disk_memo_.stats();
        const double f = static_cast<double>(swap_count_ - disk_report_swap_ ? swap_count_ - disk_report_swap_ : 1);
        std::string top;
        disk_census_.top(3, [&](const diskmemo::Key& k, uint64_t n) {
            char b[48];
            std::snprintf(b, sizeof b, "%s%016llx:%llu", top.empty() ? "" : ",",
                          static_cast<unsigned long long>(k.hi), static_cast<unsigned long long>(n));
            top += b;
        });
        std::fprintf(stderr,
                     "shdisk: swap=%llu memo=%d probes/f=%.2f hits/f=%.2f kb/f=%.1f | memo look/f=%.2f hit/f=%.2f "
                     "neg/f=%.2f load/f=%.2f entries=%zu neg=%zu full=%llu | repeated=%llu top=%s\n",
                     static_cast<unsigned long long>(swap_count_), disk_memo_on_ ? 1 : 0,
                     double(now.probes - disk_reads_base_.probes) / f, double(now.hits - disk_reads_base_.hits) / f,
                     double(now.bytes - disk_reads_base_.bytes) / 1024.0 / f,
                     double(m.lookups - disk_memo_base_.lookups) / f, double(m.hits - disk_memo_base_.hits) / f,
                     double(m.neg_hits - disk_memo_base_.neg_hits) / f, double(m.loads - disk_memo_base_.loads) / f,
                     disk_memo_.size(), disk_memo_.negatives(), static_cast<unsigned long long>(m.full),
                     static_cast<unsigned long long>(disk_census_.repeated()), top.empty() ? "-" : top.c_str());
        disk_reads_base_ = now;
        disk_memo_base_ = m;
        disk_report_swap_ = swap_count_;
        disk_census_.reset();
        disk_memo_.forget_negatives();
    }
    static bool shader_content_memo_on() {
        static const bool on = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_SHADER_CONTENT_MEMO");
            return v != nullptr && v[0] != '\0' && v[0] != '0';  // =0 opts out of the profile
        }();
        return on;
    }
    // wwhdperf NWIIU_SHADER_CONTENT_FIRST=1 (default off; only together with
    // NWIIU_SHADER_CONTENT_MEMO): see drawprep::shader_content_first_enabled.
    static bool content_first_on() {
        static const bool on = [] {
            const bool want = drawprep::shader_content_first_enabled(
                NWII_CACHED_GETENV("NWIIU_SHADER_CONTENT_FIRST"));
            const bool active = want && shader_content_memo_on();
            if (want) {
                std::fprintf(stderr, "SHADER-CONTENT-FIRST %s async_cap=%zu translation_cap=%zu\n",
                             active ? "on" : "off (needs NWIIU_SHADER_CONTENT_MEMO=1)",
                             drawprep::async_translation_cap(active, translation_cap()),
                             translation_cap());
            }
            return active;
        }();
        return on;
    }
    uint64_t content_first_shared_{};  // render thread: address keys served by content
    static constexpr size_t kShaderContentMemoCap = 8192;

    // pmasync (NWIIU_SHADER_ASYNC=1): a memo miss queues the translation on
    // the worker pool and returns nullptr (the caller skips the draw); the
    // finished translation is adopted into the memo on a later call. Gate off
    // = cached_shader() unchanged, never nullptr.
    const LatteTranslation* cached_shader_or_null(const Gx2State& state) {
        rd32census::Scope rd32_scope(rd32census::kShader);  // nxsnapspan census tag
        const RenderMemory& m1 = s1mem();  // nxresolve1: S1 reads the resolving command's memory
        // The sync path caps the memo at 512 and re-translates beyond it; a
        // cold run passes that, so async keeps a larger memo (no in-line
        // translate at the cap).
        // wwhdperf NWIIU_SHADER_CONTENT_FIRST (+ CONTENT_MEMO): the limit
        // follows NWIIU_TRANSLATION_CAP (drawprep::async_translation_cap).
        static const size_t kAsyncMemoCap =
            drawprep::async_translation_cap(content_first_on(), translation_cap());
        if (!shader_async::enabled()) {
            return inline_translate(state, inlinewhy::Reason::async_off);
        }
        // nxrender R4 NWIIU_SHADER_DRAW_MEMO: repeats inside one swap skip the fingerprints and map lookups.
        drawmemo::ShaderKey memo_key;
        if (shader_draw_memo_on_) {
            memo_key = {state.vertex_shader_address, state.pixel_shader_address, state.fetch_shader_address,
                        m1.read32(state.vertex_shader_address + 0xD4, 0),
                        m1.read32(state.vertex_shader_address + 0xD0, 0),
                        m1.read32(state.pixel_shader_address + 0xA8, 0),
                        m1.read32(state.pixel_shader_address + 0xA4, 0),
                        m1.read32(state.fetch_shader_address + 0x0C, 0),
                        m1.read32(state.fetch_shader_address + 0x08, 0),
                        ps_cube_mask(state)};
            if (const auto* hit = shader_draw_memo_.find(memo_key, swap_count_, shader_memo_gen_)) {
                current_shader_hash_ = hit->content;
                return hit->value;
            }
            const auto* found = cached_shader_or_null_full(state, kAsyncMemoCap);
            if (found != nullptr && found != uncached_shader_.get())
                shader_draw_memo_.store(memo_key, swap_count_, shader_memo_gen_, found, current_shader_hash_);
            return found;
        }
        return cached_shader_or_null_full(state, kAsyncMemoCap);
    }
    const LatteTranslation* cached_shader_or_null_full(const Gx2State& state, size_t kAsyncMemoCap) {
        const uint64_t content = shader_content_hash(state);
        current_shader_hash_ = content;
        const auto key = std::tuple{
            state.vertex_shader_address, state.pixel_shader_address,
            state.fetch_shader_address, content};
        if (const auto found = shader_translations_.find(key);
            found != shader_translations_.end()) {
            return found->second.get();
        }
        // wwhdperf: the same program content at another descriptor address
        // (per-instance shader copies) shares the stored translation.
        if (content_first_on()) {
            if (const auto* shared = drawprep::memo_share_content(
                    shader_translations_, key, shader_content_memo_, content, kAsyncMemoCap,
                    uncached_shader_)) {
                ++content_first_shared_;
                return shared;
            }
        }
        const auto adopt = [&]() -> const LatteTranslation* {
            std::lock_guard lock(ready_translations_mutex_);
            const auto ready = ready_translations_.find(key);
            if (ready == ready_translations_.end()) {
                return nullptr;
            }
            const LatteTranslation* result;
            auto adopted = std::make_shared<const LatteTranslation>(std::move(ready->second));
            disk_memo_remember(adopted);  // nxshcache
            if (content_first_on()) {
                drawprep::memo_note_content(shader_content_memo_, content, adopted,
                                            kShaderContentMemoCap);
            }
            if (shader_translations_.size() >= kAsyncMemoCap) {
                uncached_shader_ = std::move(adopted);
                result = uncached_shader_.get();
            } else {
                result = shader_translations_.emplace(key, std::move(adopted)).first->second.get();
            }
            ready_translations_.erase(ready);
            return result;
        };
        // inltrans2 NWIIU_SHADER_ASYNC_DEDUPE: one job per content; this address
        // adopts the shared result once its own input is byte-identical.
        bool dedupe = async_dedupe_on() && !translate_dedupe_.collided(content);
        const auto adopt_deduped = [&]() -> const LatteTranslation* {
            if (!dedupe || !translate_dedupe_.ready(content)) {
                return nullptr;
            }
            const auto hit = translate_dedupe_.find(content, read_shader_input(state));
            if (hit.what == transdedupe::Find::collision) {
                dedupe = false;  // this content keys per address from now on
                return nullptr;
            }
            if (hit.what != transdedupe::Find::match) {
                return nullptr;
            }
            disk_memo_remember(hit.result);  // nxshcache
            if (content_first_on()) {
                drawprep::memo_note_content(shader_content_memo_, content, hit.result,
                                            kShaderContentMemoCap);
            }
            if (shader_translations_.size() >= kAsyncMemoCap) {
                uncached_shader_ = hit.result;
                return uncached_shader_.get();
            }
            return shader_translations_.emplace(key, hit.result).first->second.get();
        };
        if (const auto* hit = adopt_deduped()) {
            return hit;
        }
        if (const auto* hit = adopt()) {
            return hit;
        }
        if (shader_translations_.size() >= kAsyncMemoCap) {
            return inline_translate(state, inlinewhy::Reason::memo_cap);
        }
        // wwhd3 NWIIU_SHADER_ASYNC_DISK_HIT: a disk-cache hit is adopted in-line
        // (bounded per swap); a miss falls through to the queue unchanged.
        // inltrans: with NWIIU_LOAD_BLOCK_ASYNC a load-window disk hit is adopted in-line
        // without budget (cheap; keeps warm loads free of skipped draws), a miss is queued.
        const bool window_async = load_block_.active() && load_block_async_on();
        if (window_async || (async_disk_hit_budget_ != 0 &&
                             async_disk_hit_swap_.take(swap_count_, async_disk_hit_budget_))) {
            if (auto* cache = shcache::ShaderCache::instance(); cache != nullptr) {
                const auto owned = read_shader_input(state);
                // nxshcache: through the disk memo (a repeat of a loaded key is answered from memory).
                if (auto shared = memo_load_hit(owned, *cache)) {
                    shader_async::queue().note_disk_hit();
                    if (content_first_on()) {
                        drawprep::memo_note_content(shader_content_memo_, content, shared,
                                                    kShaderContentMemoCap);
                    }
                    return shader_translations_.emplace(key, std::move(shared))
                        .first->second.get();
                }
            }
        }
        // yoshitrans NWIIU_LOAD_BLOCK: inside a loading window build in-line so the level
        // appears complete (the async skip is for gameplay).
        // inltrans NWIIU_LOAD_BLOCK_ASYNC=1: the window's misses go to the pool too
        // (skipped + held like the window's pipeline misses already are).
        const shader_async::Key akey = transdedupe::job_key(
            shader_async::kKindTranslate, dedupe, state.vertex_shader_address,
            state.pixel_shader_address, state.fetch_shader_address, content);
        // plantfix negative cache: a translation that failed before (no offline SPIR-V on NX) is not retried per
        // draw, in a load window either; the draw is skipped (NWIIU_SHADER_ASYNC_NEGCACHE=0: old behaviour).
        if (shader_async::queue().config().negative_cache && shader_async::queue().is_failed(akey)) {
            return nullptr;
        }
        if (inlinewhy::load_window_inline(load_block_.active(), load_block_async_on())) {
            ++load_block_inline_;
            return inline_translate_noting(state, inlinewhy::Reason::load_block, akey);
        }
        if (load_block_.active()) {
            ++load_block_async_;
        }
        auto owned = std::make_shared<OwnedShaderInput>(read_shader_input(state));
        const uint32_t pixel_address = state.pixel_shader_address;
        std::function<void()> job;
        if (dedupe) {
            job = [this, content, owned, pixel_address] {
                progress::t_replay_thread = true;  // not a render-thread stall
                glsl_dump_ps(pixel_address, owned->view());
                auto translated =
                    std::make_shared<const LatteTranslation>(translate_input(owned->view()));
                translate_dedupe_.publish(content, owned, std::move(translated));
            };
        } else {
            job = [this, key, owned, pixel_address] {
                progress::t_replay_thread = true;  // not a render-thread stall
                glsl_dump_ps(pixel_address, owned->view());
                auto translated = translate_input(owned->view());
                std::lock_guard lock(ready_translations_mutex_);
                ready_translations_.emplace(key, std::move(translated));
            };
        }
        const auto probe = [&] {
            if (dedupe) {
                return translate_dedupe_.ready(content);
            }
            std::lock_guard lock(ready_translations_mutex_);
            return ready_translations_.count(key) != 0;
        };
        switch (shader_async::queue().request(akey, std::move(job), probe)) {
        case shader_async::Verdict::skip:
        case shader_async::Verdict::failed:  // plantfix negative cache
            return nullptr;
        case shader_async::Verdict::ready:
            if (const auto* hit = dedupe ? adopt_deduped() : adopt()) {
                return hit;
            }
            return inline_translate(state, inlinewhy::Reason::ready_lost);
        case shader_async::Verdict::inline_build:
            break;
        }
        return inline_translate_noting(state, inlinewhy::Reason::skip_cap, akey);  // skip cap: translate in-line
    }

    // plantfix: an in-line translate that throws is remembered by the queue's negative cache (then rethrown, so
    // the first failure behaves as before: the draw is dropped and the error is visible).
    const LatteTranslation* inline_translate_noting(const Gx2State& state, inlinewhy::Reason why,
                                                    const shader_async::Key& akey) {
        try {
            return inline_translate(state, why);
        } catch (...) {
            if (shader_async::queue().config().negative_cache) shader_async::queue().note_failed(akey);
            throw;
        }
    }

    // inltrans NWIIU_SHADER_INLINE_WHY=1: per-reason in-line census (off = plain cached_shader).
    static bool inline_why_on() {
        static const bool on = inlinewhy::flag_on(NWII_CACHED_GETENV("NWIIU_SHADER_INLINE_WHY"));
        return on;
    }
    // inltrans2 NWIIU_SHADER_ASYNC_DEDUPE=1 (default off): see runtime/translate_dedupe.h.
    static bool async_dedupe_on() {
        static const bool on = [] {
            const bool v = transdedupe::flag_on(NWII_CACHED_GETENV("NWIIU_SHADER_ASYNC_DEDUPE"));
            if (v) std::fprintf(stderr, "SHADER-ASYNC-DEDUPE on (one translate job per content)\n");
            return v;
        }();
        return on;
    }
    static bool load_block_async_on() {
        static const bool on = [] {
            const bool v = inlinewhy::flag_on(NWII_CACHED_GETENV("NWIIU_LOAD_BLOCK_ASYNC"));
            if (v) std::fprintf(stderr, "LOAD-BLOCK-ASYNC on (load-window translates go to the pool)\n");
            return v;
        }();
        return on;
    }
    const LatteTranslation* inline_translate(const Gx2State& state, inlinewhy::Reason why) {
        if (!inline_why_on()) {
            return &cached_shader(state);
        }
        const uint64_t before = progress::counters().live_translate.load(std::memory_order_relaxed);
        const LatteTranslation* t = &cached_shader(state);
        inline_why_.note(why, progress::counters().live_translate.load(std::memory_order_relaxed) -
                                  before);
        return t;
    }
    void inline_why_report() {
        if (async_dedupe_on()) {
            std::fprintf(stderr,
                         "SHADER-ASYNC-DEDUPE swap=%llu entries=%zu fanned=%llu collisions=%llu evicted=%llu\n",
                         static_cast<unsigned long long>(swap_count_), translate_dedupe_.size(),
                         static_cast<unsigned long long>(translate_dedupe_.fanned()),
                         static_cast<unsigned long long>(translate_dedupe_.collisions()),
                         static_cast<unsigned long long>(translate_dedupe_.evicted()));
        }
        if (inline_why_on()) {
            std::fprintf(stderr, "%s load_async=%llu\n", inline_why_.line(swap_count_).c_str(),
                         static_cast<unsigned long long>(load_block_async_));
        }
    }

    static std::pair<SDL_GPUVertexElementFormat, uint32_t>
    gpu_vertex_format(uint32_t format) {
        switch (format) {
        case 13:
        case 14: return {SDL_GPU_VERTEXELEMENTFORMAT_FLOAT, 1};
        case 29:
        case 30: return {SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 2};
        case 47:
        case 48: return {SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 3};
        case 34:
        case 35: return {SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 4};
        default:
            throw std::runtime_error("unsupported GPU vertex format " +
                                     std::to_string(format));
        }
    }

    static void note_primitive_skip(uint32_t mode) {
        static std::array<uint64_t, 256> skipped{};
        if (skipped[mode & 0xFF]++ == 0) {
            std::fprintf(stderr,
                         "PRIM-SKIP mode=%u: no triangle-list form, draws of "
                         "this primitive mode are skipped\n",
                         mode);
        }
    }

    // ---- nxresolve1 NWIIU_NX_RESOLVE_AHEAD=1|verify (render_resolve.h) -------------------------------------------
    struct LiveCommand;
    // nxresolves2: one per lead slot (ra_s2_slots_), next to Resolved; written by the helper under the baton for its
    // ticket, read / swapped by stage 2 of that ticket (the helper reuses the slot only after the ticket completed).
    struct S2Slot {
        std::vector<uint32_t> vs, ps;     // packed images (kept capacity; swapped with stage 2's image buffers)
        unidirect::ZeroTails zvs, zps;    // what is known zero in vs / ps (NWIIU_NX_ZFILL_SKIP)
        uint64_t up_words{};              // captured words uploaded (uni_up_words_[0], added by stage 2)
        resolve::SpanMemo spans;          // desc: captured spans of the draw's descriptors / samplers
    };
    // Stage 1's result for stage 2 (gpu_draw_resolve -> gpu_draw_emit). Word off: a local of gpu_draw (its vectors
    // are the old function's locals). With the helper: one per lead slot (ra_slots_, ticket % lead), reused, so its
    // vectors keep their capacity (no per-draw heap traffic beyond today's).
    struct Resolved {
        uint64_t ticket{};             // helper slot: the ticket resolved into it
        std::optional<bool> ret;       // gpu_draw returns this at once (early out, fallback, async skip)
        std::exception_ptr error;      // helper: stage 1 threw; stage 2 rethrows at the command's own place
        const LatteTranslation* translated{};
        std::shared_ptr<const LatteTranslation> keep;  // helper: holds the translation when it is the uncached one
        uint64_t shader_hash{};
        PrepRecord* prep_rec{};        // word off only (a pointer into S1's table)
        prepdraw::Table<PrepRecord>::Entry* prep_entry{};
        bool prep_build{}, prep_skip{}, range_mode{};
        uint32_t max_index{}, range_first{};
        std::vector<WiiUGpu::VertexStream>* streams{};
        std::vector<uint32_t>* indices{};
        const std::vector<uint32_t>* source_indices{};
        uint64_t pkt_key{};            // the display-list site stage 1 claimed (0 = none)
        std::vector<WiiUGpu::VertexStream> streams_own;
        std::vector<uint32_t> indices_own, legacy_own, source_own;
        std::vector<int> triangles_own;
        std::vector<WiiUGpu::VertexStream> rec_streams;  // helper: the reused record's views (copied in stage 1)
        std::shared_ptr<const std::vector<uint32_t>> rec_indices;
        // nxresolves2 (NWIIU_NX_RESOLVE_S2): stage-2 parts the helper prepared for this ticket. s2 = the slot's
        // own S2Slot (helper slots only; null for gpu_draw's local, redo and verify results: word off costs nothing)
        S2Slot* s2{};
        bool s2_uni{}, s2_desc{};
        void reset_result() {
            ret.reset();
            error = nullptr;
            translated = nullptr;
            keep.reset();
            shader_hash = 0;
            prep_rec = nullptr;
            prep_entry = nullptr;
            prep_build = prep_skip = range_mode = false;
            max_index = range_first = 0;
            streams = nullptr;
            indices = nullptr;
            source_indices = nullptr;
            pkt_key = 0;
            rec_streams.clear();
            rec_indices.reset();
            s2_uni = s2_desc = false;
        }
    };
    // S1 code reads guest memory and the queued command through these: word off = today's (mem_, current_live_);
    // with the helper = the command stage 1 is resolving (bound under the baton by ra_bind).
    const RenderMemory& s1mem() const { return ra_ != nullptr ? ra_mem_ : mem_; }
    const LiveCommand* s1_live() const { return ra_ != nullptr ? ra_s1_live_ : current_live_; }
    // Render thread: the baton, or nothing when this thread already holds it (a barrier command runs under it).
    struct RaLock {
        WiiURenderer& r;
        bool locked;
        explicit RaLock(WiiURenderer& self) : r(self), locked(!self.ra_held_) {
            if (!locked) return;
            feat::use(feat::resolve_batons);  // featlog evidence
            if (!r.ra_->baton().try_lock()) {
                const waitsite::TagScope tag(waitsite::kBaton);  // yoshiwaits
                const uint64_t t0 = resolve::now_ns();
                r.ra_->baton().lock();
                r.ra_->counters().baton_wait_ns += resolve::now_ns() - t0;
            }
            r.ra_held_ = true;
        }
        ~RaLock() {
            if (!locked) return;
            r.ra_held_ = false;
            r.ra_->baton().unlock();
        }
        RaLock(const RaLock&) = delete;
        RaLock& operator=(const RaLock&) = delete;
    };
    // Under the baton: point stage 1 at queued command c (its copies view and generation epoch). c == nullptr: a
    // command without draw inputs (surface op).
    void ra_bind(const LiveCommand* c, const rthread::SnapView* view) {
        ra_s1_live_ = c;
        ra_mem_.overlay(view);
        if (c != nullptr) {
            stream_cache_.set_gen_epoch(c->gen_epoch);  // nxgen (live_service sets them with the word off)
            shader_memo_.set_gen_epoch(c->gen_epoch);   // nxL1
        }
    }
    Resolved& ra_slot(uint64_t ticket) { return ra_slots_[ticket & (ra_slots_.size() - 1)]; }
    // A queued command whose stage 1 the helper may run: a plain draw whose stage 1 reads nothing stage 2 writes.
    // Everything else is a barrier: it runs whole on the render thread under the baton.
    bool ra_ahead(const LiveCommand& c) const {
        if (c.surface || c.event != Gx2Event::draw) return false;
        const Gx2State& s = c.state;
        if (s.stream_out.draw_mask != 0 || !s.color_buffers[0].valid) return false;
        if (special_state_on_ && specialstate::draw_action(true, s.special_flags) != specialstate::DrawAction::normal)
            return false;
        // ps_cube_mask reads render targets unless the guest took the mask by value
        if ((cube_on() || tex_array_on()) && !c.cube_valid) return false;
        if (so_test_ && so_test_marks(s)) return false;  // tests: a pretend stream-out draw (queues a job)
        return true;
    }
    // NWIIU_SO_BATCH=1 with the helper: a draw that reads memory a pending stream-out job writes is a barrier (the
    // render thread flushes, then runs it whole). Under the baton (so_batch_ changes only under it with the helper:
    // stream-out draws and non-draw commands are barriers, the read / idle flushes take the baton). Jobs are added
    // only by barriers before the ticket and flushes only remove them, so "not pending" stays true until it runs.
    bool ra_so_pending(const LiveCommand& c) const {
        if (ra_test_ == 6) return false;  // NWIIU_NX_RESOLVE_TEST=nosopend: BUG on purpose (negative control)
        return !so_batch_.empty() && so_batch_.reads_pending(c.state);
    }
    // End of stage 1 with the helper on: what stage 2 needs from S1 tables is copied, the record is built now.
    void ra_seal(const Gx2State& state, Resolved& R) {
        if (R.translated == uncached_shader_.get()) R.keep = uncached_shader_;
        if (R.prep_skip) {
            R.rec_streams.assign(R.prep_rec->streams.begin(), R.prep_rec->streams.end());
            R.rec_indices = R.prep_rec->indices;
            ++prep_draw_.stats().reused;
        }
        const bool rects = state.last_draw.mode == 0x13 && uses_constant_indexed_rect_shader(*R.translated);
        if (rects) R.source_own.assign(R.source_indices->begin(), R.source_indices->end());
        else R.source_own.clear();
        R.source_indices = &R.source_own;
        if (!rects) prep_build_record(R, s1mem());  // the rectangle path never builds one
        R.prep_rec = nullptr;
        R.prep_entry = nullptr;
        R.prep_build = false;
    }
    // Helper thread, under the baton: stage 1 of ticket t into its slot.
    void ra_helper_resolve(uint64_t t) {
        LiveCommand* c = live_ring_->peek_ticket(t);
        Resolved& R = ra_slot(t);
        R.reset_result();
        R.ticket = t;
        const rthread::SnapView view(c->snaps.data(), c->snaps.size(), live_snap_ ? live_snap_->base() : nullptr,
                                     &ra_snap_sorted_, c->targets.data(), c->target_count);
        if (ra_test_ == 3) std::this_thread::sleep_for(std::chrono::microseconds((t * 37) % 200));
        ra_bind(c, &view);
        try {
            R.ret = gpu_draw_resolve(c->state, R, false);
        } catch (...) {
            R.error = std::current_exception();
        }
        pkt_cur_ = nullptr;  // S1's packet ends with its stage 1
        if (s2_.parts() && R.s2 != nullptr && !R.error && !R.ret.has_value()) ra_s2_ahead(c->state, R);  // nxresolves2
        ra_mem_.overlay(nullptr);
        if (ra_test_ == 4 && !R.ret.has_value() && !R.error) R.shader_hash ^= 0x5A5A5A5Aull;
    }
    // ---- nxresolves2 NWIIU_NX_RESOLVE_S2 (render_resolve.h S2Config) ------------------------------------------
    // Helper, under the baton, after a successful stage 1 of ticket R.ticket (ra_mem_ bound to its view). Reads only
    // the queued command (state by value), its captured bytes and fixed configuration; writes only R's S2Slot.
    void ra_s2_ahead(const Gx2State& state, Resolved& R) {
        const uint64_t t0 = resolve::now_ns();
        S2Slot& S = *R.s2;
        const RenderMemory& m = ra_mem_;
        const LatteTranslation& tr = *R.translated;
        if (s2_.desc) {
            S.spans.clear();
            const auto put = [&](uint32_t a, uint32_t n) {
                if (a != 0) S.spans.put(a, n, m.captured_span(a, n));
            };
            for (const uint32_t slot : tr.vs_sampler_slots) {
                if (slot >= state.vertex_texture_addresses.size()) continue;
                const uint32_t d = state.vertex_texture_addresses[slot];
                put(d, 0x88);
                put(d, kPktDescBytes);
            }
            for (const uint32_t slot : tr.ps_sampler_slots) {
                if (slot >= state.pixel_texture_addresses.size()) continue;
                const uint32_t d = state.pixel_texture_addresses[slot];
                put(d, 0x88);
                put(d, kPktDescBytes);
                if (slot < state.pixel_sampler_addresses.size()) {
                    const uint32_t a = state.pixel_sampler_addresses[slot];
                    put(a, 8);
                    put(a, drawdeltatex::kSampBytes);
                }
            }
            for (const auto& cb : state.color_buffers)
                if (cb.valid) put(cb.args[0], 0x88);
            put(state.depth_buffer_address, 0x88);
            put(state.depth_buffer_address, 0x40);
            if (ra_test_ == 8) S.spans.corrupt_first(4);  // NWIIU_NX_RESOLVE_TEST=s2desc: BUG on purpose
            R.s2_desc = true;
            ++s2k_.h_desc;
        }
        if (s2_.uni) {
            // the images gpu_uniforms_direct builds, but only from captured bytes: a range that is not captured would
            // be read live at stage 2's time, so stage 2 builds that draw's images itself (h_uni_refused)
            bool ok = true;
            S.up_words = 0;
            const auto upload = [&](uint32_t address, std::span<uint32_t> words) {
                if constexpr (std::endian::native == std::endian::little) {
                    if (const auto* bytes = m.captured_span(address, static_cast<uint32_t>(words.size_bytes()))) {
                        std::memcpy(words.data(), bytes, words.size_bytes());
                        S.up_words += words.size();
                        return;
                    }
                }
                ok = false;
            };
            static const std::vector<LatteUniformBlockRef> kNoRefs;
            static const std::vector<uint32_t> kNoFetch;
            const auto& vrefs = tr.vertex_ubind ? kNoRefs : tr.vertex_uniform_blocks;
            const auto& vfetch = tr.vertex_ubind ? kNoFetch : tr.vertex_fetch_blocks;
            const auto& prefs = tr.fragment_ubind ? kNoRefs : tr.fragment_uniform_blocks;
            const auto& pfetch = tr.fragment_ubind ? kNoFetch : tr.fragment_fetch_blocks;
            try {
                const auto build = [&](std::vector<uint32_t>& out, unidirect::ZeroTails& zero,
                                       std::span<const uint32_t> regs, std::span<const Gx2UniformBlockState> blocks,
                                       const std::vector<LatteUniformBlockRef>& refs,
                                       const std::vector<uint32_t>& fetch, size_t tail) {
                    if (zfill_skip_) unidirect::assemble_reuse(out, zero, regs, blocks, refs, fetch, tail, upload);
                    else unidirect::assemble(out, regs, blocks, refs, fetch, tail, upload);
                };
                build(S.vs, S.zvs, state.uniforms.vertex(), state.vertex_uniform_blocks, vrefs, vfetch, 4u);
                if (ok)
                    build(S.ps, S.zps, state.uniforms.pixel(), state.pixel_uniform_blocks, prefs, pfetch,
                          4u + kLatteRtCompMapSlots + kLatteShadowSlots);
            } catch (...) {
                ok = false;
                S.zvs.reset();
                S.zps.reset();
            }
            if (ok) {
                if (ra_test_ == 7 && !S.vs.empty()) S.vs[0] ^= 0x00800000u;  // NWIIU_NX_RESOLVE_TEST=s2uni: BUG on purpose
                R.s2_uni = true;
                ++s2k_.h_uni;
            } else {
                ++s2k_.h_uni_refused;
            }
        }
        if (ra_test_ == 9) {  // NWIIU_NX_RESOLVE_TEST=s2race: BUG on purpose (TSan control), stage-2 state, no baton
            static volatile uint32_t sink;
            sink = cur_depth_image_;
        }
        s2k_.h_ns += resolve::now_ns() - t0;
    }
    void s2_bad(const char* what, uint32_t address) const {
        if (s2k_.bad++ < 16)
            std::fprintf(stderr, "nxs2-bad swap=%llu ticket=%llu what=%s address=%08X\n",
                         static_cast<unsigned long long>(swap_count_), static_cast<unsigned long long>(current_ticket_),
                         what, address);
    }
    // Stage 2, uni: the helper's images become this draw's (buffers and their zero records swapped, no copy). The
    // slot keeps the old buffers for its next ticket; capacity never shrinks (the uniform pool counts it).
    void s2_adopt_uniforms(S2Slot& S, std::vector<uint32_t>& vs, unidirect::ZeroTails& zvs, std::vector<uint32_t>& ps,
                           unidirect::ZeroTails& zps) {
        if (S.vs.capacity() < vs.capacity()) S.vs.reserve(vs.capacity());
        if (S.ps.capacity() < ps.capacity()) S.ps.reserve(ps.capacity());
        vs.swap(S.vs);
        ps.swap(S.ps);
        std::swap(zvs, S.zvs);
        std::swap(zps, S.zps);
        uni_up_words_[0] += S.up_words;
        ++s2k_.r_uni_used;
    }
    void s2_check_uniforms(const S2Slot& S, const std::vector<uint32_t>& vs, const std::vector<uint32_t>& ps) {
        ++s2k_.r_verified;
        if (S.vs != vs) s2_bad("uni-vs", 0);
        else if (S.ps != ps) s2_bad("uni-ps", 0);
    }
    // gpu_draw_emit's span memo for one draw (desc), reset when the draw ends
    struct S2MemoScope {
        WiiURenderer& r;
        S2MemoScope(WiiURenderer& self, const Resolved& R) : r(self) {
            if (R.s2_desc && R.s2 != nullptr) {
                r.s2_memo_ = &R.s2->spans;
                if (!r.s2_.verify) ++r.s2k_.r_desc_used;
            }
        }
        ~S2MemoScope() { r.s2_memo_ = nullptr; }
        S2MemoScope(const S2MemoScope&) = delete;
        S2MemoScope& operator=(const S2MemoScope&) = delete;
    };
    struct RaSource {
        WiiURenderer& r;
        uint64_t submitted() const { return r.live_ring_->submitted(); }
        uint64_t completed() const { return r.live_ring_->completed(); }
        bool failed() const { return r.live_ring_->failed(); }
        resolve::Kind kind(uint64_t t) const {
            const LiveCommand* c = r.live_ring_->peek_ticket(t);
            return c != nullptr && r.ra_ahead(*c) && !r.ra_so_pending(*c) ? resolve::Kind::ahead : resolve::Kind::barrier;
        }
        void resolve(uint64_t t) { r.ra_helper_resolve(t); }
    };
    // Render thread, gpu_draw with the helper on: the helper's result for this draw, or stage 1 here.
    Resolved& ra_resolved(const Gx2State& state) {
        if ((ra_test_ == 1 || ra_test_ == 6) && !ra_held_ && current_live_ != nullptr && &state == live_state_of(current_live_))
            while (ra_->resolved() < current_ticket_ && !live_ring_->failed()) std::this_thread::yield();
        RaLock lock(*this);
        auto& k = ra_->counters();
        const uint64_t t = current_ticket_;
        const bool queued = current_live_ != nullptr && &state == live_state_of(current_live_);
        Resolved* R = nullptr;
        if (queued && ra_->resolved() >= t) {
            R = &ra_slot(t);
            if (R->ticket != t) throw std::logic_error("nxresolve: result slot holds another ticket");
            if (ra_mode_ == resolve::Mode::verify) ra_verify(state, *R);
        } else {
            // not reached by the helper yet (or a state that is not the queued one: redo, counted)
            R = queued ? &ra_slot(t) : &ra_redo_;
            R->reset_result();
            R->ticket = queued ? t : 0;
            ra_bind(current_live_, current_view_);
            const uint64_t t0 = resolve::now_ns();
            try {
                R->ret = gpu_draw_resolve(state, *R, false);
            } catch (...) {
                pkt_cur_ = nullptr;
                if (queued) ra_->mark(t);  // the ticket is done (stage 2 rethrows at its place)
                throw;
            }
            pkt_cur_ = nullptr;
            k.s1_self_ns += resolve::now_ns() - t0;
            if (queued) {
                ra_->mark(t);
                ++k.self;
            } else {
                ++k.redo;
            }
        }
        if (queued && R->pkt_key != 0) {
            bool fresh = false;
            pkt2_cur_ = pkt2_table_.find_or_claim(R->pkt_key, swap_count_, fresh);
        }
        return *R;
    }
    // NWIIU_NX_RESOLVE_AHEAD=verify: stage 1 again here (under the baton) and the same result or bad=.
    void ra_verify(const Gx2State& state, const Resolved& got) {
        auto& k = ra_->counters();
        Resolved& V = ra_verify_;
        V.reset_result();
        ra_bind(current_live_, current_view_);
        std::exception_ptr error;
        try {
            V.ret = gpu_draw_resolve(state, V, false);
        } catch (...) {
            error = std::current_exception();
        }
        pkt_cur_ = nullptr;
        ++k.verified;
        const char* why = nullptr;
        const auto streams_of = [](const Resolved& r) -> std::span<const WiiUGpu::VertexStream> {
            return r.prep_skip ? std::span<const WiiUGpu::VertexStream>(r.rec_streams)
                               : std::span<const WiiUGpu::VertexStream>(*r.streams);
        };
        const auto indices_of = [](const Resolved& r) -> std::span<const uint32_t> {
            return r.prep_skip ? std::span<const uint32_t>(*r.rec_indices) : std::span<const uint32_t>(*r.indices);
        };
        if ((error != nullptr) != (got.error != nullptr)) why = "error";
        else if (error != nullptr) why = nullptr;
        else if (V.ret != got.ret) why = "ret";
        else if (!V.ret.has_value()) {
            if (V.shader_hash != got.shader_hash || V.translated == nullptr || got.translated == nullptr)
                why = "shader";
            else if (V.max_index != got.max_index || V.range_first != got.range_first) why = "range";
            else {
                const auto a = streams_of(V), b = streams_of(got);
                const auto ia = indices_of(V), ib = indices_of(got);
                if (a.size() != b.size()) why = "streams";
                for (size_t i = 0; why == nullptr && i < a.size(); ++i) {
                    const auto ab = a[i].bytes(), bb = b[i].bytes();
                    if (a[i].location != b[i].location || a[i].format != b[i].format || a[i].pitch != b[i].pitch ||
                        ab.size() != bb.size() || !std::equal(ab.begin(), ab.end(), bb.begin()))
                        why = "stream bytes";
                }
                if (why == nullptr && (ia.size() != ib.size() || !std::equal(ia.begin(), ia.end(), ib.begin())))
                    why = "indices";
            }
        }
        if (why != nullptr && k.bad++ < 16)
            std::fprintf(stderr, "nxresolve-bad swap=%llu ticket=%llu draw#=%llu what=%s vs=%08X ps=%08X\n",
                         static_cast<unsigned long long>(swap_count_), static_cast<unsigned long long>(current_ticket_),
                         static_cast<unsigned long long>(state.draw_count), why, state.vertex_shader_address,
                         state.pixel_shader_address);
    }
    // First live_service call (render thread, every word parsed): refusals, then the helper.
    void ra_start() {
        ra_pending_ = false;
        const char* why = nullptr;
        if (!live_ || live_serial_) why = "needs NWIIU_RENDER_THREAD=1";
        else if (live_verify_ || live_shadow_) why = "NWIIU_RENDER_THREAD_VERIFY / read check";
        else if (so_batch_mode_ == 2 || so_gpu_on_ || so_guest_sync_ || so_audit_ || so_hoist_depth_ != 0)
            why = "stream-out GPU batching (NWIIU_SO_BATCH=2 / SO_GPU / SO_HOIST / SO_GUEST_SYNC / SO_AUDIT)";
        else if (prep_draw_mode_ == prepdraw::Mode::Verify || prep_draw_mode_ == prepdraw::Mode::Profile)
            why = "NWIIU_PREP_DRAW=verify|profile";
        else if (pkt_mode_ == drawpkt::Mode::verify) why = "NWIIU_NX_DRAW_PACKET=verify";
        else if (cpprof::on()) why = "NWIIU_CP_PROF / NWIIU_NX_DRAW_STAGES (single-thread profile)";
        else {
            for (const char* k : {"NWIIU_VISUAL_TRACE", "NWIIU_GPU_DRAW_TRACE", "NWIIU_RENDER_TRACE", "NWIIU_TARGET_DUMP",
                                  "NWIIU_DRAW_INPUT_DUMP", "NWIIU_VTX_CACHE_VERIFY", "NWIIU_RECT_DUMP", "NWIIU_FRAG_DUMP",
                                  "NWIIU_SHADER_DUMP", "NWIIU_VISUAL_GLSL", "NWIIU_GPU_RENDER_SWAP",
                                  "NWIIU_GPU_SKIP_TO_SWAP", "NWIIU_CAPTURE_EXPERIMENT_FILE",
                                  "NWIIU_SHADER_CONTENT_MEMO_VERIFY"}) {
                if (std::getenv(k) != nullptr) {
                    why = k;
                    break;
                }
            }
        }
        if (why != nullptr) {
            std::fprintf(stderr, "nxresolve: mode=%s refused (%s), word off\n", resolve::mode_name(ra_mode_), why);
            if (const char* v = std::getenv("NWIIU_NX_RESOLVE_S2"); resolve::parse_s2(v).on() || (v && v[0]))
                std::fprintf(stderr, "nxs2: NWIIU_NX_RESOLVE_S2=%s refused (needs the resolve helper), word off\n", v);
            return;
        }
        if (const char* t = std::getenv("NWIIU_NX_RESOLVE_TEST")) {
            const std::string_view v{t};
            ra_test_ = v == "first" ? 1 : v == "never" ? 2 : v == "slow" ? 3 : v == "scramble" ? 4 : v == "race" ? 5 : v == "nosopend" ? 6 : v == "s2uni" ? 7 : v == "s2desc" ? 8 : v == "s2race" ? 9 : 0;
        }
        const uint32_t lead = resolve::parse_lead(std::getenv("NWIIU_NX_RESOLVE_LEAD"));
        ra_slots_.resize(lead);
        s2_start(lead);  // nxresolves2 (before the helper starts: it reads s2_ and the slots)
        if (pkt_table_.on()) {
            pkt2_table_.configure(pkt_table_.capacity());
            pkt2_table_.set_recycle(pkt_table_.recycle());
        }
        ra_ = std::make_unique<resolve::Coordinator>(lead);
        ra_->rebase(live_ring_->completed());
        ra_prev_render_ns_ = resolveprof::thread_cpu_ns();
        if (ra_test_ != 2) {
            ra_thread_ = std::thread([this] {
                threadrole::apply(threadrole::Role::resolve);  // Switch: core 2, below the Cafe worker
                RaSource source{*this};
                resolve::helper_loop(*ra_, source);
            });
        }
        ra_kick_.store(ra_.get(), std::memory_order_release);
        std::fprintf(stderr, "nxresolve: mode=%s lead=%u helper=on (stage 1 on the resolve thread)\n",
                     resolve::mode_name(ra_mode_), lead);
    }
    // nxresolves2: NWIIU_NX_RESOLVE_S2 (render thread, ra_start, before the helper exists)
    void s2_start(uint32_t lead) {
        const char* v = std::getenv("NWIIU_NX_RESOLVE_S2");
        resolve::S2Config c = resolve::parse_s2(v);
        if (!c.on()) {
            if (v != nullptr && v[0] != '\0' && std::strcmp(v, "0") != 0)
                std::fprintf(stderr, "nxs2: NWIIU_NX_RESOLVE_S2=%s not understood, word off\n", v);
            return;
        }
        if (c.so) std::fprintf(stderr, "nxs2: part so not built (stream-out compute is not in stage 2), ignored\n");
        c.so = false;
        if (c.uni && uniform_direct_mode_ != unidirect::Mode::On) {
            std::fprintf(stderr, "nxs2: part uni off (needs NWIIU_UNIFORM_DIRECT=1)\n");
            c.uni = false;
        }
        if (!c.on()) {
            std::fprintf(stderr, "nxs2: NWIIU_NX_RESOLVE_S2=%s leaves no part, word off\n", v);
            return;
        }
        if (ra_test_ == 7 || ra_test_ == 8 || ra_test_ == 9)
            std::fprintf(stderr, "nxs2: TEST FAULT %s\n", ra_test_ == 7 ? "s2uni" : ra_test_ == 8 ? "s2desc" : "s2race");
        s2_ = c;
        ra_s2_slots_.clear();
        ra_s2_slots_.resize(lead);
        for (uint32_t i = 0; i < lead; ++i) ra_slots_[i].s2 = s2_.parts() ? &ra_s2_slots_[i] : nullptr;
        std::fprintf(stderr, "nxs2: NWIIU_NX_RESOLVE_S2=%s (stage-2 parts on the resolve helper)\n",
                     resolve::s2_name(s2_).c_str());
    }
    void ra_stop() {
        if (ra_ == nullptr) return;
        ra_kick_.store(nullptr, std::memory_order_release);
        ra_->stop();
        if (ra_thread_.joinable()) ra_thread_.join();
    }
    // live_stats, under the baton: the resolve: line.
    void ra_window() {
        const uint64_t render_now = resolveprof::thread_cpu_ns();
        const uint64_t main_now = ra_main_cpu_.load(std::memory_order_relaxed);
        const auto cpu = [](uint64_t now, uint64_t prev) {
            return prev != 0 && now >= prev ? static_cast<double>(now - prev) / 300.0 / 1e6 : -1.0;
        };
        auto& k = ra_->counters();
        framelog::print("%s%s\n",
                        resolve::window_line(swap_count_, ra_mode_, live_commands_, k.helper + k.self + k.redo,
                                             live_busy_ns_, cpu(render_now, ra_prev_render_ns_),
                                             cpu(main_now, ra_prev_main_ns_), k)
                            .c_str(),
                        s2_.on() ? resolve::s2_line(s2_, s2k_).c_str() : "");  // nxresolves2
        ra_prev_render_ns_ = render_now;
        ra_prev_main_ns_ = main_now;
    }

    // ---- nxdrawpkt NWIIU_NX_DRAW_PACKET (draw_packet.h) ----------------------------------------------------------
    // Stage 1 (S1 state). The packet of the queued draw being executed (by its display-list site), for the length of
    // one gpu_draw (gpu_draw resets pkt_cur_ / pkt2_cur_ at its end). Sync / async modes and immediate draws have no
    // site: no packet. Word off, stage 2 uses the same entry (pkt2_cur_ = pkt_cur_); nxresolve1 with the helper,
    // stage 2 claims the same key in its own table (pkt2_table_: same keys in the same order and swaps, so the two
    // tables sweep alike), because a later stage 1 may move or sweep pkt_table_ entries while stage 2 still runs.
    void pkt_claim(const Gx2State& state, Resolved& R) {
        pkt_cur_ = nullptr;
        R.pkt_key = 0;
        const LiveCommand* live = s1_live();
        if (pkt_mode_ == drawpkt::Mode::off || live == nullptr || &state != live_state_of(live)) return;
        ++pkt_stats_.draws;
        const uint64_t key = live->site.key();
        if (key == 0) return;
        ++pkt_stats_.site;
        bool fresh = false;
        pkt_cur_ = pkt_table_.find_or_claim(key, swap_count_, fresh);
        pkt_stats_.claims += fresh;  // nxpktcache
        R.pkt_key = key;
    }
    void pkt_mismatch(const char* slot, const char* what, uint32_t a, uint32_t b) {
        if (pkt_stats_.bad_logged >= 24) return;
        ++pkt_stats_.bad_logged;
        const auto& site = current_live_->site;
        std::fprintf(stderr, "pkt-mismatch slot=%s site=%llu:%u what=%s a=%08X b=%08X swap=%llu\n", slot,
                     static_cast<unsigned long long>(site.rec_id), site.index, what, a, b,
                     static_cast<unsigned long long>(swap_count_));
    }
    // Slot 1, shader: the translation of (vs, ps, fs, content) without the three ShaderMemo map lookups, the
    // combine and the translation map lookup. Hit = same addresses and cube mask, and the memo handle still holds
    // (same entries, program generations, descriptor and fetch bytes). The translation map is append-only (no
    // erase anywhere), so a stored pointer into it stays valid.
    const LatteTranslation* pkt_shader(const Gx2State& state) {
        rd32census::Scope rd32_scope(rd32census::kShader);  // nxsnapspan census tag
        const RenderMemory& m1 = s1mem();  // nxresolve1: S1 reads the resolving command's memory
        auto& p = pkt_cur_->p;
        auto& st = pkt_stats_.shader;
        ++st.lookups;
        const drawprep::ShaderTriple triple{state.vertex_shader_address, state.pixel_shader_address,
                                            state.fetch_shader_address};
        const uint32_t cube = ps_cube_mask(state);
        const LatteTranslation* hit = nullptr;
        if (!p.s1) ++st.miss_new;
        else if (p.vs != triple.vs || p.ps != triple.ps || p.fs != triple.fs || p.cube != cube) ++st.miss_key;
        else if (pkt_stable_ & drawpkt::kStableShader) {
            // nxpktcache: the three entries' own serials + erase epoch (another program's rehash does not count)
            if (p.h.struct_epoch != shader_memo_.struct_epoch()) ++st.miss_epoch;
            else if (!shader_memo_.handle_hit_stable(m1, p.h)) ++st.miss_check;
            else hit = p.translation;
        } else if (p.h.epoch != shader_memo_.epoch()) ++st.miss_epoch;
        else if (!shader_memo_.handle_hit(m1, p.h)) ++st.miss_check;
        else hit = p.translation;
        if (hit != nullptr) {
            ++st.hit;
            if (pkt_mode_ == drawpkt::Mode::fast) {
                current_shader_hash_ = p.content;
                return hit;
            }
            ++st.checked;
            const LatteTranslation* fresh = cached_shader_or_null(state);
            if (fresh != hit || current_shader_hash_ != p.content) {
                ++st.bad;
                pkt_mismatch("shader", fresh != hit ? "translation" : "content", triple.vs, triple.ps);
                p.s1 = false;
            }
            return fresh;
        }
        p.s1 = false;
        const LatteTranslation* t = cached_shader_or_null(state);
        uint64_t combined = 0;
        drawprep::ShaderMemo::Handle h;
        if (t == nullptr || !shader_memo_on_ || !shader_memo_.make_handle(triple, h, combined) ||
            mix_cube(combined, cube) != current_shader_hash_) {
            ++st.uncache;
            return t;
        }
        const auto found = shader_translations_.find(std::tuple{triple.vs, triple.ps, triple.fs, current_shader_hash_});
        if (found == shader_translations_.end() || found->second.get() != t) {  // the over-cap / in-line copy
            ++st.uncache;
            return t;
        }
        p.s1 = true;
        p.vs = triple.vs;
        p.ps = triple.ps;
        p.fs = triple.fs;
        p.cube = cube;
        p.content = current_shader_hash_;
        p.translation = t;
        p.h = h;
        return t;
    }
    // Slot 2, textures: the static-upload outcome of gpu_sampled_texture per (site, stage slot), without its
    // lookups (target / alias / surface-cache / depth walks, layered and mip checks, the texture map). Kept only
    // when the slow path ended in the decoded-texture map and no colour target, surface-cache entry or depth
    // target names the image (then every earlier branch of that function needs a key that does not exist yet:
    // the insert counters of those maps are the epoch; erasing cannot create one). Hit = same descriptor and
    // sampler addresses, same effective descriptor bytes (binding copy / captured / live, as desc_read32 reads
    // them) and sampler bytes (RT_MIP reads them), same epoch, not this draw's depth image. A hit still runs
    // refresh_gpu_texture (content generation / signature / movie serial) and the LRU stamp (once per swap).
    static constexpr uint32_t kPktDescBytes = drawpkt::kTexDescBytes;
    using PktTexProbe = drawpkt::TexProbe<WiiUGpu::Texture, TextureKey, Surface, TexSource>;
    using PktTex = drawpkt::TexEntry<WiiUGpu::Texture, TextureKey, Surface, TexSource>;
    uint64_t pkt_tex_epoch() const {
        return gpu_targets_.inserts() + depth_targets_.inserts() + depth_targets_.erases() + surface_cache_.inserts() +
               gpu_textures_.erases() + tex_preload_adopted_.inserts() + dres_retargets_;
    }
    // The descriptor's bytes as every desc_read32 of this draw would read them, when one source covers all.
    const uint8_t* pkt_desc_bytes(uint32_t d) const {
        rd32census::DescScope rd32_scope;  // nxsnapspan census tag
        if (texture_view_ != nullptr) {
            if (texture_view_->covers(d, kPktDescBytes)) return texture_view_->bytes.data() + (d - texture_view_->address);
            if (texture_view_->size != 0 && d < texture_view_->address + texture_view_->size &&
                texture_view_->address < d + kPktDescBytes)
                return nullptr;  // partly from the copy
        }
        if (desc_overlay_ != nullptr) return nullptr;
        if (const uint8_t* p = cap_span(d, kPktDescBytes)) return p;  // nxresolves2 desc
        return mem_.live_span(d, kPktDescBytes);
    }
    bool pkt_image_shared(uint32_t image, bool depth = false) const {
        if (const auto it = gpu_targets_.lower_bound(TargetKey{image}); it != gpu_targets_.end() && it->first[0] == image)
            return true;
        if (surface_cache_.has_image(image)) return true;
        if (depth) return false;  // nxtexkey: a sampled-depth outcome is a depth target by definition
        for (const auto& [key, entry] : depth_targets_)
            if (std::get<0>(key)[0] == image) return true;
        return false;
    }
    // drawpkt::tex_slot's view of this renderer.
    struct PktTexSide {
        WiiURenderer& r;
        const TargetKey* output_key;
        const uint8_t* desc_bytes(uint32_t d) const { return r.pkt_desc_bytes(d); }
        const uint8_t* sampler_bytes(uint32_t a) const {
            if (const uint8_t* p = r.cap_span(a, 8)) return p;  // nxresolves2 desc
            return r.mem_.live_span(a, 8);
        }
        bool need_sampler(uint32_t a) const { return r.rt_mip_on_ && a != 0; }
        uint64_t tex_epoch() const { return r.pkt_tex_epoch(); }
        uint32_t depth_image() const { return r.cur_depth_image_; }
        bool image_shared(uint32_t image, bool depth) const { return r.pkt_image_shared(image, depth); }
        static uint32_t image_of(const Surface& v) { return v.image; }
        uint64_t swap() const { return r.swap_count_; }
        TexSource last_src() const { return r.last_sample_src_; }
        static bool same(const WiiUGpu::Texture& a, const WiiUGpu::Texture& b) { return a.handle == b.handle; }
        WiiUGpu::Texture slow(uint32_t d, uint32_t sampler, PktTexProbe& probe) {
            r.pkt_probe_ = &probe;
            struct Clear { PktTexProbe*& p; ~Clear() { p = nullptr; } } clear{r.pkt_probe_};
            return r.gpu_sampled_texture(d, output_key, sampler);
        }
        WiiUGpu::Texture hit(PktTex& e) {
            if (e.depth) [[unlikely]] {  // nxtexkey: gpu_sampled_depth's gpu_bind path without the walks
                auto& entry = *static_cast<DepthEntry*>(e.aux);
                if (entry.pending.pending()) {
                    r.gpu_->clear_depth(entry.texture, entry.pending);
                    entry.pending = {};
                    ++entry.writes;
                }
                r.last_sample_src_ = TexSource::depth_gpu;
                return entry.texture;
            }
            if (e.stamp != r.swap_count_) {
                r.gpu_texture_used_[e.key] = r.swap_count_;  // nxm4 LRU stamp, as the slow path
                e.stamp = r.swap_count_;
            }
            r.refresh_gpu_texture(e.key, e.value, *e.tex);
            r.last_sample_src_ = e.src;
            return *e.tex;
        }
        void mismatch(uint32_t d, uint32_t slot, bool texture) { r.pkt_mismatch("tex", texture ? "texture" : "source", d, slot); }
    };
    WiiUGpu::Texture pkt_texture(uint32_t slot, uint32_t descriptor, const TargetKey* output_key, uint32_t sampler) {
        PktTexSide side{*this, output_key};
        return drawpkt::tex_slot<PktTexSide, PktTex, PktTexProbe>(side, pkt2_cur_->p.tex, slot, descriptor, sampler,
                                                                  pkt_stats_.tex, pkt_mode_ == drawpkt::Mode::verify, 0,
                                                                  pkt_bytekey_);
    }
    // nxdeltatex NWIIU_NX_DRAW_DELTA_TEX=1|verify (draw_delta_tex.h): the texture and sampler units of the previous
    // draws, per stage slot, under the texture packet slot's rules. Render thread (or the synchronous renderer).
    drawdeltatex::Mode dtex_mode_{drawdeltatex::parse(std::getenv("NWIIU_NX_DRAW_DELTA_TEX"))};
    std::unique_ptr<drawdeltatex::State<PktTex>> dtex_{[this]() -> std::unique_ptr<drawdeltatex::State<PktTex>> {
        if (dtex_mode_ == drawdeltatex::Mode::off) return nullptr;
        const char* fault_word = std::getenv("NWIIU_NX_DRAW_DELTA_TEX_FAULT");  // tests only
        const uint32_t faults = drawdeltatex::parse_faults(fault_word);
        std::fprintf(stderr, "nxdeltatex: NWIIU_NX_DRAW_DELTA_TEX=%s (texture + sampler units per stage slot%s%s)\n",
                     dtex_mode_ == drawdeltatex::Mode::verify ? "verify" : "1", faults ? ", TEST FAULTS " : "",
                     faults ? fault_word : "");
        return std::make_unique<drawdeltatex::State<PktTex>>(faults);
    }()};
    uint64_t dtex_swaps_{};
    uint32_t dtex_logged_{};
    // tex_slot's view for the kept units: a miss asks the packet slot when packets are on (and takes the outcome
    // it stored for this call), else today's lookup; verify always checks against today's lookup.
    struct DtTexSide : PktTexSide {
        uint32_t stage_slot;
        bool direct;
        WiiUGpu::Texture slow(uint32_t d, uint32_t sampler, PktTexProbe& probe) {
            if (direct || r.pkt2_cur_ == nullptr) return PktTexSide::slow(d, sampler, probe);  // nxresolve1: S2 packet
            const WiiUGpu::Texture t = r.pkt_texture(stage_slot, d, output_key, sampler);
            for (const auto& e : r.pkt2_cur_->p.tex) {
                if (e.slot == stage_slot) {
                    if (e.valid) probe = {true, e.tex, e.key, e.value, e.src};  // refilled or hit for this call
                    break;
                }
            }
            return t;
        }
        WiiUGpu::Texture hit(PktTex& e) {
            if (r.dtex_->faults() & drawdeltatex::kFaultNoRefresh) {  // negative control only
                r.last_sample_src_ = e.src;
                return *e.tex;
            }
            return PktTexSide::hit(e);
        }
        void mismatch(uint32_t d, uint32_t slot, bool texture) {
            if (r.dtex_logged_ >= 24) return;
            ++r.dtex_logged_;
            std::fprintf(stderr, "dtex-mismatch kind=%s slot=%u descriptor=%08X swap=%llu\n",
                         texture ? "texture" : "source", slot, d, static_cast<unsigned long long>(r.swap_count_));
        }
    };
    // The texture of one stage slot (vertex: slot, pixel: 32 + slot), as gpu_draw binds it.
    WiiUGpu::Texture draw_texture(uint32_t stage_slot, uint32_t descriptor, const TargetKey* output_key,
                                  uint32_t sampler) {
        if (dtex_) {
            const bool verify = dtex_mode_ == drawdeltatex::Mode::verify;
            DtTexSide side{{*this, output_key}, stage_slot, verify};
            return dtex_->texture<DtTexSide, PktTexProbe>(side, stage_slot, descriptor, sampler, verify);
        }
        return pkt2_cur_ != nullptr ? pkt_texture(stage_slot, descriptor, output_key, sampler)
                                   : gpu_sampled_texture(descriptor, output_key, sampler);
    }
    void dtex_command() {  // a non-draw command ends the sequence
        if (dtex_) dtex_->reset();
    }
    void dtex_swap() {
        if (!dtex_ || ++dtex_swaps_ % 300 != 0) return;
        std::fprintf(stderr, "%s\n",
                     drawdeltatex::State<PktTex>::format(dtex_->take(), dtex_swaps_, 300.0, dtex_mode_,
                                                         dtex_->checked(), dtex_->bad()).c_str());
    }
    // Slot 3, geometry: the PREP-DRAW lookup (prep_lookup: content key with the index digest, blacklist, table
    // probe, span check) per site. Hit = every key input except the index bytes equal (compared as a word image,
    // no hashing), index bytes and every span of the record unchanged by write generation (known for this
    // command), no table erase or blacklist change since, and the table entry still holds the same record
    // (serial). Needs PREP_DRAW=1|verify reuse and NX_GEN span kind fast without verify (boot line).
    bool pkt_geom_mode() const {
        return gen_map_ != nullptr && gen_cfg_.fast && !gen_cfg_.verify && gen_cfg_.has(wgen::kSpan) &&
               vtx_cache_fast_on_ && gen_map_->usable();
    }
    // Every input of prep_draw_key except the index bytes (and the translation / flags it depends on), unhashed.
    bool pkt_geom_image(const Gx2State& state, const LatteTranslation& translated, std::vector<uint64_t>& k,
                        drawpkt::GeomSpan& index) {
        const RenderMemory& m1 = s1mem();  // nxresolve1: S1 reads the resolving command's memory
        const auto& d = state.last_draw;
        k.push_back(reinterpret_cast<uintptr_t>(&translated));
        k.push_back(current_shader_hash_);
        k.push_back(uint64_t{vtx_int_on_} | uint64_t{instance_fetch_on()} << 1 | uint64_t{instancing_on()} << 2 |
                    uint64_t{special_state_on_} << 3);
        k.push_back((uint64_t{d.indexed} << 63) ^ (uint64_t{d.mode} << 32) ^ d.count);
        k.push_back((uint64_t{d.index_type} << 32) ^ d.offset);
        k.push_back((uint64_t{d.instances} << 32) ^ d.base_instance);
        uint64_t sw = 0;
        k.push_back(specialstate::prep_key_word(special_state_on_, state.special_flags, sw));
        k.push_back(sw);
        if (d.indexed) {
            const uint32_t index_size = d.index_type == 0 || d.index_type == 4 ? 2u : 4u;
            const uint64_t isz = uint64_t{d.count} * index_size;
            if (isz == 0 || isz > (4u << 20) || uint64_t{d.indices} + isz > (uint64_t{1} << 32)) return false;
            index = {d.indices, static_cast<uint32_t>(isz), 0};
        }
        for (const auto& input : translated.vertex_inputs) {
            if (input.buffer >= state.attribute_buffers.size()) return false;
            const auto& b = state.attribute_buffers[input.buffer];
            k.push_back((uint64_t{b.valid} << 63) ^ (uint64_t{input.buffer} << 56) ^ b.address);
            k.push_back((uint64_t{b.size} << 32) ^ b.stride);
        }
        const auto tex = [&](uint32_t descriptor) {
            k.push_back(descriptor);
            if (descriptor == 0) return;
            for (const uint32_t off : {0x04u, 0x08u, 0x14u, 0x24u, 0x84u}) k.push_back(m1.read32(descriptor + off, 0));
        };
        for (const uint32_t slot : translated.vs_sampler_slots)
            tex(slot < state.vertex_texture_addresses.size() ? state.vertex_texture_addresses[slot] : 0);
        for (const uint32_t slot : translated.ps_sampler_slots)
            tex(slot < state.pixel_texture_addresses.size() ? state.pixel_texture_addresses[slot] : 0);
        return true;
    }
    using PktGeomEntry = prepdraw::Table<PrepRecord>::Entry;
    struct PktGeomSide {
        WiiURenderer& r;
        const Gx2State& state;
        const LatteTranslation& translated;
        bool mode() const { return r.pkt_geom_mode(); }
        bool image(std::vector<uint64_t>& out, drawpkt::GeomSpan& index) {
            return r.pkt_geom_image(state, translated, out, index);
        }
        uint32_t range_gen(uint32_t a, uint32_t n) const { return r.gen_map_->range_gen(a, n); }
        uint32_t gen_epoch() const { return r.s1_live()->gen_epoch; }
        uint64_t epoch() const { return r.prep_draw_.erases() + r.prep_blacklist_epoch_; }
        PrepLookup slow(drawpkt::GeomProbe<PktGeomEntry>& probe) {
            const PrepLookup look = r.prep_lookup(state, translated);
            if (look.rec == nullptr) return look;
            probe.ok = true;
            probe.entry = look.entry;
            probe.serial = look.rec->serial;
            probe.spans_ok = true;
            for (const auto& [key, sig] : look.rec->spans) {
                uint64_t lo = 0, hi = 0;
                // span_signature's generation path covers exactly these spans (else it hashes: not kept)
                if (!drawprep::stream_span(key, lo, hi) || hi > (uint64_t{1} << 32) || hi - lo > 0xFFFFFFFFull) {
                    probe.spans_ok = false;
                    break;
                }
                probe.spans.push_back({static_cast<uint32_t>(lo), static_cast<uint32_t>(hi - lo), 0});
            }
            return look;
        }
        bool alive(const drawpkt::GeomEntry<PktGeomEntry>& e) const {
            return e.entry->payload.built && e.entry->payload.serial == e.serial;
        }
        PrepLookup stored(const drawpkt::GeomEntry<PktGeomEntry>& e) const { return {&e.entry->payload, e.entry, false}; }
        PrepLookup hit(drawpkt::GeomEntry<PktGeomEntry>& e) {
            auto& st = r.prep_draw_.stats();  // as prep_draw_key + probe count a hit
            ++st.draws;
            ++st.eligible;
            r.prep_draw_.touch(*e.entry, r.swap_count_);
            return stored(e);
        }
        static bool same(const PrepLookup& a, const PrepLookup& b) { return a == b; }
        void mismatch(const char* what) { r.pkt_mismatch("geom", what, state.vertex_shader_address, state.last_draw.indices); }
    };
    PrepLookup pkt_geom(const Gx2State& state, const LatteTranslation& translated) {
        rd32census::Scope rd32_scope(rd32census::kVertex);  // nxsnapspan census tag
        PktGeomSide side{*this, state, translated};
        return drawpkt::geom_slot(side, pkt_cur_->p.geom, pkt_geom_scratch_, pkt_stats_.geom,
                                  pkt_mode_ == drawpkt::Mode::verify, 0, rarena_on_ ? &pkt_geom_reuse_ : nullptr);
    }
    // ---- nxcull NWIIU_NX_DRAW_CULL=profile|verify|1 (draw_cull.h), render thread only ----
    drawcull::Mode cull_mode_{[] {
        const auto m = drawcull::parse_mode(std::getenv("NWIIU_NX_DRAW_CULL"));
        if (m != drawcull::Mode::off) std::fprintf(stderr, "nxcull: mode=%s\n", drawcull::mode_name(m));
        return m;
    }()};
    struct CullSlice {
        drawcull::Slice slice;
        LatteStreamOutProgram blocks;  // uniform / fetch block lists only (text dropped)
    };
    std::map<std::array<uint64_t, 2>, std::unique_ptr<CullSlice>> cull_slices_;
    const LatteTranslation* cull_last_t_{};
    std::array<uint64_t, 2> cull_last_key_{};
    CullSlice* cull_last_{};
    drawcull::Stats cull_stats_;
    std::vector<uint32_t> cull_uni_;
    uint64_t cull_bad_logged_{};
    uint64_t cull_prev_swap_{};
    // The slice of a translation (translated once per content key, on this thread).
    // A translation without a disk-cache content key: the slice key is the content of its VS input
    // (program bytes, register words, vertex inputs), memoised per translation for one swap.
    std::unordered_map<const LatteTranslation*, std::array<uint64_t, 2>> cull_keymemo_;
    std::array<uint64_t, 2> cull_content_key(const Gx2State& state, const LatteTranslation& translated) {
        if (translated.cache_key != std::array<uint64_t, 2>{}) return translated.cache_key;
        if (auto it = cull_keymemo_.find(&translated); it != cull_keymemo_.end()) return it->second;
        std::array<uint64_t, 2> k{0xcbf29ce484222325ull, 0x84222325cbf29ce4ull};
        try {
            std::vector<uint32_t> regs(0xD0 / 4);
            for (uint32_t i = 0; i < regs.size(); ++i) regs[i] = mem_.read32(state.vertex_shader_address + i * 4, 0);
            std::vector<uint8_t> vs(mem_.read32(state.vertex_shader_address + 0xD0, 0));
            mem_.read_bytes(mem_.read32(state.vertex_shader_address + 0xD4, 0), vs, 0);
            k[0] = so_fnv(vs.data(), vs.size(), k[0]);
            k[0] = so_fnv(regs.data(), regs.size() * 4, k[0]);
            for (const auto& in : translated.vertex_inputs) k[1] = so_fnv(&in, sizeof in, k[1]);
            k[1] = so_fnv(&k[0], sizeof k[0], k[1] ^ vs.size());
        } catch (const std::exception&) {
            k = {};
        }
        if (cull_keymemo_.size() > 4096) cull_keymemo_.clear();
        cull_keymemo_[&translated] = k;
        return k;
    }
    CullSlice* cull_slice(const Gx2State& state, const LatteTranslation& translated,
                          const std::array<uint64_t, 2>& key) {
        if (cull_last_t_ == &translated && cull_last_key_ == key) return cull_last_;
        auto& slot = cull_slices_[key];
        if (!slot) {
            slot = std::make_unique<CullSlice>();
            ++cull_stats_.slices;
            try {
                const auto words = [this](uint32_t address, uint32_t count) {
                    std::vector<uint32_t> v(count);
                    for (uint32_t i = 0; i < count; ++i) v[i] = mem_.read32(address + i * 4, 0);
                    return v;
                };
                const std::vector<uint32_t> vs_regs = words(state.vertex_shader_address, 0xD0 / 4);
                std::vector<uint8_t> vs(mem_.read32(state.vertex_shader_address + 0xD0, 0));
                mem_.read_bytes(mem_.read32(state.vertex_shader_address + 0xD4, 0), vs, 0);
                slot->blocks = translate_position_slice(vs, vs_regs, translated.vertex_inputs);
                slot->slice = drawcull::prove_text(slot->blocks.glsl);
            } catch (const std::exception&) {
                slot->slice.why = drawcull::kTranslate;
            }
            std::string().swap(slot->blocks.glsl);
            if (!slot->slice.ok()) slot->slice.program = socpu::Program{};  // memory: keep only the verdict
        }
        cull_last_t_ = &translated;
        cull_last_key_ = key;
        cull_last_ = slot.get();
        return cull_last_;
    }
    // Returns true when the GPU call is to be skipped (mode 1 only).
    bool cull_draw(const Gx2State& state, const LatteTranslation& translated,
                   std::span<const WiiUGpu::VertexStream> streams, std::span<const uint32_t> indices,
                   const WiiUGpu::Raster* raster, const WiiUGpu::Texture& target) {
        const uint64_t t0 = cpprof::now_ns();
        auto& st = cull_stats_;
        ++st.draws;
        struct Done {
            drawcull::Stats& st;
            uint64_t t0;
            ~Done() { st.slice_ns += cpprof::now_ns() - t0; }
        } done{st, t0};
        static const bool debug_pos = NWII_CACHED_GETENV("NWIIU_GPU_DEBUG_SOLID") != nullptr ||
                                      NWII_CACHED_GETENV("NWIIU_GPU_DEBUG_VERTEX") != nullptr;
        if (debug_pos || !drawprep::triangle_expandable(state.last_draw.mode) || state.last_draw.instances > 1 ||
            state.stream_out.draw_mask != 0 || indices.empty())
            return false;
        ++st.eligible;
        const auto why = [&](drawcull::Why w) {
            ++st.why[w];
            return false;
        };
        const auto key = cull_content_key(state, translated);
        if (key == std::array<uint64_t, 2>{}) return why(drawcull::kNoKey);
        CullSlice* cs = cull_slice(state, translated, key);
        const drawcull::Slice& sl = cs->slice;
        if (!sl.ok()) return why(sl.why);
        ++st.proven;
        // bounds over the decoded stream the GPU reads
        drawcull::Box box;
        std::span<const uint8_t> data;
        uint32_t pitch = 16;
        std::span<const uint32_t> idx;
        static const float kZero[4] = {};
        if (sl.slot >= 0) {
            if (static_cast<size_t>(sl.slot) >= translated.vertex_inputs.size()) return why(drawcull::kNoStream);
            const uint32_t sem = translated.vertex_inputs[sl.slot].semantic;
            const WiiUGpu::VertexStream* vs = nullptr;
            for (const auto& s : streams)
                if (s.location == sem) vs = &s;
            if (vs == nullptr || vs->gpu_buffer != nullptr || vs->pitch == 0) return why(drawcull::kNoStream);
            data = vs->bytes();
            pitch = vs->pitch;
            const size_t verts = data.size() / pitch;
            if (verts == 0) return why(drawcull::kNoStream);
            if (verts > indices.size()) idx = indices;  // fewer listed vertices than the stream holds
            if (!drawcull::bounds(data, pitch, sl.comps, idx, box)) return why(drawcull::kNonFinite);
        } else {
            data = {reinterpret_cast<const uint8_t*>(kZero), sizeof kZero};
        }
        size_t image_words = 0;
        try {
            image_words = so_fill_uniforms(mem_, state, cs->blocks, sl.program, cull_uni_);
        } catch (const std::exception&) {
            return why(drawcull::kUniforms);
        }
        if (sl.program.uniform_words > image_words) return why(drawcull::kUniforms);
        drawcull::Map map;
        drawcull::Why rw{};
        if (!drawcull::reconstruct(sl, cull_uni_.data(), cull_uni_.size(), map, &rw)) return why(rw);
        ++st.bounded;
        const int plane = drawcull::test_box(map, box);
        st.note_class((target.width << 16) | (target.height & 0xFFFFu), plane >= 0);
        if (plane < 0) return false;
        ++st.would;
        if (cull_mode_ == drawcull::Mode::verify) {
            ++st.verified;
            const uint64_t bad = drawcull::verify_outside(sl, cull_uni_.data(), cull_uni_.size(), data, pitch, plane, idx);
            if (bad != 0) {
                ++st.cullbad;
                if (cull_bad_logged_++ < 16)
                    std::fprintf(stderr, "cullbad swap=%llu draw#=%llu vs=%08X plane=%d bad=%lld\n",
                                 static_cast<unsigned long long>(swap_count_),
                                 static_cast<unsigned long long>(state.draw_count), state.vertex_shader_address,
                                 plane, bad == UINT64_MAX ? -1ll : static_cast<long long>(bad));
            }
            return false;
        }
        if (cull_mode_ != drawcull::Mode::on) return false;
        if (raster != nullptr && (raster->clear.depth || raster->clear.stencil)) {
            ++st.kept_clear;  // the pass applies this draw's clear as its load op
            return false;
        }
        if (gpu_->query_active()) {
            ++st.kept_query;
            return false;
        }
        ++st.dropped;
        return true;
    }
    void cull_report() {
        const double frames = static_cast<double>(swap_count_ - cull_prev_swap_);
        std::fprintf(stderr, "%s\n", drawcull::format_line(cull_stats_, cull_mode_, swap_count_, frames).c_str());
        cull_stats_ = drawcull::Stats{};
        cull_prev_swap_ = swap_count_;
    }
    void cull_swap() {
        if (cull_mode_ == drawcull::Mode::off) return;
        cull_keymemo_.clear();  // translations may be replaced between swaps
        cull_last_t_ = nullptr;
        if (swap_count_ % 300 == 0) cull_report();
    }
    void pkt_report() {
        std::fputs(drawpkt::report(pkt_stats_, pkt_last_, swap_count_,
                                   static_cast<double>(swap_count_ - pkt_last_swap_), pkt_table_.size(),
                                   pkt_table_.capacity(), pkt_table_.sweeps())
                       .c_str(),
                   stderr);
        if (pkt_bytekey_ != drawpkt::ByteKey::off) {  // featlog evidence (nxtexkey)
            feat::use(feat::tex_bytekey_hits, (pkt_stats_.tex.bk_hit - pkt_last_.tex.bk_hit) +
                                                  (pkt_stats_.tex.depth_hit - pkt_last_.tex.depth_hit));
            feat::use(feat::tex_bytekey_bad, pkt_stats_.tex.bk_bad - pkt_last_.tex.bk_bad);
        }
        pkt_last_ = pkt_stats_;
        pkt_last_swap_ = swap_count_;
    }

    bool gpu_draw(const Gx2State& state, SDL_Texture* software_target) {
        CostScope cost(render_timing_ ? &render_cost_.draw_ns : nullptr);
        cpprof::DrawScope cp_draw;  // nucp S0 NWIIU_CP_PROF: phase marks below
        resolveprof::DrawScope resolve_draw(resolve_prof_.get());  // nxresolve0: S1 until split()
        struct PktReset {  // nxdrawpkt: this draw's packets end with the draw (was PktScope)
            WiiURenderer& r;
            ~PktReset() {
                if (r.ra_ == nullptr) r.pkt_cur_ = nullptr;  // nxresolve1: with the helper, S1 state (reset under the baton)
                r.pkt2_cur_ = nullptr;
            }
        } pkt_reset{*this};
        Resolved local;  // word off: today's per-draw locals
        Resolved* rp = &local;
        if (ra_ == nullptr) {
            local.ret = gpu_draw_resolve(state, local, cp_draw.active);
            pkt2_cur_ = pkt_cur_;
        } else {
            rp = &ra_resolved(state);  // nxresolve1: the helper's result, or stage 1 here under the baton
        }
        Resolved& R = *rp;
        if (R.error) std::rethrow_exception(R.error);
        if (R.ret.has_value()) return *R.ret;
        resolve_draw.split();  // nxresolve0: S2 from here (targets, textures, uniforms, raster, draw)
        if (s2_.profile) [[unlikely]] {  // nxresolves2: s2 split into tex / uni / emit
            s2_t_tex_ = s2_t_uni_ = 0;
            const uint64_t t0 = resolve::now_ns();
            struct Mark {
                WiiURenderer& r;
                uint64_t t0;
                ~Mark() {
                    const uint64_t t1 = resolve::now_ns();
                    const uint64_t tex = r.s2_t_tex_ != 0 ? r.s2_t_tex_ : t1;
                    const uint64_t uni = r.s2_t_uni_ != 0 ? r.s2_t_uni_ : tex;
                    r.s2k_.r_tex_ns += tex - t0;
                    r.s2k_.r_uni_ns += uni - tex;
                    r.s2k_.r_emit_ns += t1 - uni;
                }
            } mark{*this, t0};
            return gpu_draw_emit(state, R, software_target, cp_draw);
        }
        return gpu_draw_emit(state, R, software_target, cp_draw);
    }
    // nxresolve1: stage 1 of a draw (shader + geometry lookup, vertex decode, index expansion, every early-out
    // before them). Returns a value = gpu_draw returns it now; nullopt = R holds what stage 2 reads. Runs on the
    // render thread (word off, or a draw the helper has not reached) or on the helper (NWIIU_NX_RESOLVE_AHEAD), always
    // under the baton with the word on; touches only S1 state (render_resolve.h).
    std::optional<bool> gpu_draw_resolve(const Gx2State& state, Resolved& R, bool cp_active) {
        const RenderMemory& m1 = s1mem();
        const bool color_writes = gx2_color_writes_enabled(state.cb_color_control);
        const uint32_t target_mask = color_writes ? state.cb_target_mask : 0;
        if (!color_writes && (!raster_on_ || !gpu_->depth_supported())) {
            return true;
        }
        // pmvisual NWIIU_SKIP_MASKED=1: a draw whose CB_TARGET_MASK is 0 writes
        // no colour (the game's depth-only pre-pass). Without RASTER_STATE there
        // is no depth attachment and no colour write mask, so such a draw would
        // paint its (depth, 0, 0, 1) output into the scene colour target (the red
        // cast of the harbour / title-loop floor). Nothing to draw.
        static const bool skip_masked =
            NWII_CACHED_GETENV("NWIIU_SKIP_MASKED") != nullptr;
        if (skip_masked && !raster_on_ && state.cb_target_mask == 0) {
            return true;
        }
        if (!drawprep::triangle_expandable(state.last_draw.mode) &&
            !draws_lines(state.last_draw.mode)) {
            // tphd: points / lines (Twilight Princess HD draws a line strip
            // at boot) have no triangle-list form; skip the draw (also on the
            // software path) instead of aborting the run. NWIIU_PRIM_LINES
            // draws the line modes with a line-list pipeline.
            note_primitive_skip(state.last_draw.mode);
            return true;
        }
        bool so_gpu_none = false;  // nxresolve1: the helper never sees stream-out batching (refused with the word)
        bool& so_gpu_draw = ra_ != nullptr ? so_gpu_none : so_gpu_draw_;
        const auto fallback = [&](std::string_view reason, uint32_t input_buffer = UINT32_MAX) {
            return draw_fallback(state, reason, input_buffer, so_gpu_draw, s1_live(), current_shader_hash_, false);
        };
        if (state.vertex_shader_address == 0 ||
            state.pixel_shader_address == 0 ||
            state.fetch_shader_address == 0) {
            return fallback("missing-shader-address");
        }
        pkt_claim(state, R);  // nxdrawpkt: this draw's packet (pkt_cur_), null = today's path; reset in gpu_draw
        if (const char* skip = NWII_CACHED_GETENV("NWIIU_GPU_SKIP_SHADER");
            skip != nullptr) {
            const uint32_t address =
                static_cast<uint32_t>(std::strtoul(skip, nullptr, 16));
            if (state.vertex_shader_address == address ||
                state.pixel_shader_address == address) {
                return fallback("shader-disabled-by-environment");
            }
        }
        const LatteTranslation* translated_ptr{};
        try {
            {
                framecost::Scope cost(framecost::Translate);
                translated_ptr = pkt_cur_ != nullptr ? pkt_shader(state) : cached_shader_or_null(state);
            }
            if (translated_ptr == nullptr) {
                return true;  // NWIIU_SHADER_ASYNC: translating, skip the draw
            }
        } catch (const std::exception& error) {
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
                state.draw_count <= 40) {
                std::fprintf(stderr, "GPU-FALLBACK draw#%llu %s\n",
                             static_cast<unsigned long long>(state.draw_count),
                             error.what());
                const uint32_t address = state.vertex_shader_address;
                const uint32_t size = m1.read32(address + 0xD0, 0);
                const uint32_t data = gx2_shader_address(m1, address, 0xD4);
                std::fprintf(stderr,
                             "GPU-VS-DATA shader=%08X size=%08X data=%08X bytes=",
                             address, size, data);
                for (uint32_t i = 0; i < 16 && i < size; ++i) {
                    std::fprintf(stderr, "%02X",
                                 m1.read8(data + i, 0));
                }
                std::fputc('\n', stderr);
                static bool shader_dumped = false;
                if (!shader_dumped) {
                    shader_dumped = true;
                    std::vector<uint8_t> bytes(size);
                    m1.read_bytes(data, bytes, 0);
                    std::ofstream dump("/tmp/colorsplash-vs.bin",
                                       std::ios::binary);
                    dump.write(reinterpret_cast<const char*>(bytes.data()),
                               static_cast<std::streamsize>(bytes.size()));
                }
            }
            return fallback(error.what());
        }
        const LatteTranslation& translated = *translated_ptr;
        if (live_snap_level_ >= 2 && s1_live() != nullptr) live_use_publish(state, translated);
        if (cp_active) {
            cpprof::mark(cpprof::Shader);
            if (!translated.vertex_fetch_blocks.empty() || !translated.fragment_fetch_blocks.empty())
                cpprof::count(cpprof::FetchDraws);
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            state.draw_count <= 40) {
            std::fprintf(
                stderr,
                "GPU-DRAW draw#%llu vs=%08X ps=%08X fs=%08X inputs=%zu "
                "samplers=%zu\n",
                static_cast<unsigned long long>(state.draw_count),
                state.vertex_shader_address, state.pixel_shader_address,
                state.fetch_shader_address, translated.vertex_inputs.size(),
                translated.ps_sampler_slots.size());
        }

        // NWIIU_VTX_RANGE=1: indices read once (min/max in the same pass), only
        // vertices [min_index, max_index] decoded, triangles rebased by
        // min_index. Falls back to the legacy whole-buffer path for a
        // pathological range.
        // pm-prepdraw stage 1 (NWIIU_PREP_DRAW=1|verify): look the draw up by
        // content. A hit with current source spans skips index read, stream
        // decode and triangle expansion (=1); verify also runs them and compares.
        PrepRecord* prep_rec = nullptr;
        prepdraw::Table<PrepRecord>::Entry* prep_entry = nullptr;
        bool prep_build = false;
        const bool prep_reuse = (prep_draw_mode_ == prepdraw::Mode::Reuse ||
                                 prep_draw_mode_ == prepdraw::Mode::Verify) &&
                                prep_reuse_allowed() &&
                                !so_gpu_draw;  // yoshidraw2: memory under pending records is stale
        if (prep_reuse) {
            // nxdrawpkt slot 3: the same lookup through this site's packet
            const PrepLookup look = pkt_cur_ != nullptr ? pkt_geom(state, translated) : prep_lookup(state, translated);
            prep_rec = look.rec;
            prep_entry = look.entry;
            prep_build = look.build;
        }
        const bool prep_skip = prep_rec != nullptr && prep_draw_mode_ == prepdraw::Mode::Reuse;
        if (cp_active) {
            cpprof::mark(cpprof::Prep);
            cpprof::count(prep_skip ? cpprof::PrepReused : cpprof::LegacyGeom);
        }
        prep_keys_.clear();
        std::vector<uint32_t>& legacy_source_indices =  // nxdrawalloc: reused member when the word is on
            rarena_on_ ? rarena_legacy_indices_ : R.legacy_own;
        legacy_source_indices.clear();
        drawprep::IndexRange index_range;
        bool range_mode = false;
        if (vtx_range_on_ && !prep_skip) {
            rd32census::Scope rd32_scope(rd32census::kIndex);  // nxsnapspan census tag
            index_range = drawprep::read_indices(
                m1, drawprep_desc(state.last_draw), prep_source_indices_);
            range_mode = !index_range.empty &&
                         index_range.max_index - index_range.min_index <
                             drawprep::max_range_vertices;
        }
        if (range_mode || vtx_cache_on_ || shader_memo_on_) {
            prep_stats_tick(state);
        }
        if (so_gpu_draw && !range_mode) {  // yoshidraw2: gathers need the index range
            so_gpu_draw = false;
            ++so_stats_.read_sites[3];
            so_flush(sobatch::Read);
        }
        bool so_gpu_served = false;
        if (prep_draw_mode_ == prepdraw::Mode::Profile) {
            prep_draw_profile(state, translated);
        }
        if (!range_mode && !prep_skip) {
            if (rarena_on_) draw_indices_into(state.last_draw, legacy_source_indices, m1);
            else draw_indices_into(state.last_draw, legacy_source_indices, m1);
            if (vtx_range_on_) {
                ++prep_fallback_draws_;
            }
        }
        const std::vector<uint32_t>& source_indices =
            range_mode ? prep_source_indices_ : legacy_source_indices;
        uint32_t max_index = source_indices.empty()
                                       ? 0
                                       : (range_mode
                                              ? index_range.max_index
                                              : *std::max_element(
                                                    source_indices.begin(),
                                                    source_indices.end()));
        uint32_t range_first = range_mode ? index_range.min_index : 0;
        if (prep_skip) {
            max_index = prep_rec->max_index;
            range_first = prep_rec->range_first;
        }
        // nucp S1 NWIIU_DRAW_SCRATCH=1: per-draw vectors are reused members.
        // nxresolve1: with the helper every queued draw keeps its own (slot) vectors until stage 2 is done
        std::vector<WiiUGpu::VertexStream>& streams =
            draw_scratch_on_ && ra_ == nullptr ? draw_scratch_.streams : R.streams_own;
        const bool stream_pool = rarena_on_ && (draw_scratch_on_ || ra_ != nullptr);  // nxdrawalloc: last draw's byte buffers back
        if (stream_pool)
            for (auto& old_stream : streams) rarena_stream_bufs_.give(std::move(old_stream.data));
        streams.clear();
        // A prepared hit already checked the fetch program and owns the
        // decoded streams. Verification and instanced draws still decode.
        if (!prep_skip) streams.reserve(translated.vertex_inputs.size());
        const auto& rates = !prep_skip && instance_fetch_on()
                                ? fetch_rates(state) : no_fetch_rates();
        for (const auto& input : prep_skip ? no_vertex_inputs() : translated.vertex_inputs) {
            rd32census::Scope rd32_scope(rd32census::kVertex);  // nxsnapspan census tag
            if (input.buffer >= state.attribute_buffers.size()) {
                return fallback("vertex-input-buffer-index-out-of-range");
            }
            auto source = state.attribute_buffers[input.buffer];
            // Instance inputs start at the guest base instance. Vertex-rate
            // attributes in the same buffer retain their original address.
            if (instance_rate_input(rates, input.semantic)) {
                const uint64_t skip = uint64_t{source.stride} * state.last_draw.base_instance;
                if (skip && !drawprep::instance_element_fits(
                        source.address, source.size, skip, input.offset,
                        drawprep::element_bytes(input.data_format)))
                    return fallback("instance-base-out-of-range", input.buffer);
                source.address += static_cast<uint32_t>(skip);
                source.size -= static_cast<uint32_t>(skip);
                source.stride = 0;
            }
            if (!source.valid && (input.buffer == 0 || !state.attribute_buffers[0].valid ||
                                  instance_rate_input(rates, input.semantic) ||
                                  max_index >= 65536 || range_first > max_index)) {
                return fallback("vertex-input-buffer-invalid", input.buffer);
            }
            if (source.stride == 0 && max_index >= 1000000) {
                return fallback("constant-attribute-index-too-large", input.buffer);
            }
            // 15 = 16_16 and 31 = 16_16_16_16 (integer, norm/scaled per
            // num_format; Color Splash UI quads), expanded to float4 below.
            // 1 = 8 (single unorm/uint/scaled byte, read by the narrow path
            // as a one-component attribute).
            const bool narrow = input.data_format == 1 ||
                                input.data_format == 25 ||
                                input.data_format == 32 ||
                                input.data_format == 16 ||
                                input.data_format == 26 ||
                                input.data_format == 7 ||
                                input.data_format == 15 ||
                                input.data_format == 31;
            const uint32_t narrow_n =
                input.data_format == 1
                    ? 1u
                : (input.data_format == 16 || input.data_format == 7 ||
                   input.data_format == 15)
                    ? 2u
                    : 4u;
            if (!narrow && input.data_format != 13 && input.data_format != 14 &&
                input.data_format != 29 && input.data_format != 30 &&
                input.data_format != 47 && input.data_format != 48 &&
                input.data_format != 34 && input.data_format != 35) {
                // Not expressible on the GPU path: use the software fallback
                // instead of aborting the whole run.
                return fallback("unsupported-vertex-format",
                                input.data_format);
            }
            const auto [format, components] =
                narrow ? std::pair{SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 4u}
                       : gpu_vertex_format(input.data_format);
            const uint32_t vertices = source.stride == 0
                                          ? max_index + 1
                                          : source.size / source.stride;
            WiiUGpu::VertexStream stream{
                input.semantic, format, components * 4, {}};
            if (stream_pool) stream.data = rarena_stream_bufs_.take();  // empty, capacity of an earlier stream
            if (!source.valid) {
                // A shared fetch shader can declare extra inputs for lighting
                // even on unlit quads. Keep the same pipeline layout and supply
                // default components without reading an unbound guest address.
                const size_t count = max_index - range_first + 1;
                stream.data.resize(count * components * sizeof(float), 0);
                if (components == 4) {
                    constexpr float one = 1.0f;
                    for (size_t i = 0; i < count; ++i) {
                        std::memcpy(stream.data.data() + (4 * i + 3) * sizeof(float),
                                    &one, sizeof(one));
                    }
                }
                streams.push_back(std::move(stream));
                continue;
            }
            if (so_gpu_draw && !so_batch_.empty() && so_batch_.overlaps(source.address, source.size)) {
                // yoshidraw2 NWIIU_SO_GPU: pending records -> gather on the GPU
                sobatch::Gather g;
                const uint32_t available = source.stride == 0 ? 0u : source.size / source.stride;
                const auto serve = sobatch::plan_gather(
                    so_batch_.jobs(), source.address, source.stride, input.offset,
                    drawprep::wide_components(input.data_format),
                    drawprep::element_bytes(input.data_format), input.endian, range_first,
                    max_index - range_first + 1, available, g);
                ++so_stats_.serves[serve];
                if (serve == sobatch::ServeOk && !narrow) {
                    gpu_->so_gpu_gather(g, stream);
                    so_gpu_served = true;
                    streams.push_back(std::move(stream));
                    continue;
                }
                if (serve != sobatch::ServeNotPending) {
                    so_gpu_draw = false;
                    ++so_stats_.read_sites[4];
                    so_flush(sobatch::Read);  // the rest of this draw reads memory
                }
            }
            if (range_mode || vtx_cache_on_) {
                const auto prep_t0 = prep_clock();
                struct PrepTimer {
                    WiiURenderer* self;
                    std::chrono::steady_clock::time_point t0;
                    ~PrepTimer() { self->prep_ns_streams_ += self->prep_since(t0); }
                } prep_timer{this, prep_t0};
                // VTX_CACHE alone: whole bound buffer through the fast kernels
                // (legacy extent), cached by raw-byte signature.
                const uint32_t range_count =
                    range_mode ? max_index - range_first + 1 : vertices;
                const drawprep::InputFmt fmt{input.data_format, input.offset,
                                             input.endian, input.num_format,
                                             input.is_signed,
                                             vtx_int_on_ &&
                                                 vertex_attr_is_int(true, input.num_format)};
                const uint32_t available =
                    source.stride == 0 ? 0u : source.size / source.stride;
                const uint32_t stream_first = range_mode ? range_first : 0u;
                prep_verts_legacy_ += vertices;
                prep_verts_decoded_ += range_count;
                const auto decode_into = [&](std::vector<uint8_t>& out) {
                    out.assign(static_cast<size_t>(range_count) * stream.pitch,
                               0);
                    drawprep::decode_vertices(m1, fmt, source.address,
                                              source.stride, available,
                                              stream_first, range_count,
                                              out.data());
                };
                if (vtx_cache_on_) {
                    const drawprep::StreamKey key{
                        source.address, source.stride, input.offset,
                        input.data_format, input.endian, input.num_format,
                        input.is_signed ? 1u : 0u, stream_first, range_count,
                        available};
                    if (prep_build || prep_rec != nullptr) prep_keys_.push_back(key);
                    const auto signature = [&](bool fresh = true) {
                        if (vtx_cache_fast_on_) {
                            return stream_cache_.span_signature(
                                m1, key, swap_count_, fresh);
                        }
                        return drawprep::raw_stream_signature(m1, key);
                    };
                    if (vtx_view_on_) {
                        if (auto hit = stream_cache_.find_shared(
                                key, swap_count_, signature)) {
                            stream.view = std::move(hit);
                        } else {
                            std::vector<uint8_t> fresh;
                            decode_into(fresh);
                            auto shared = stream_pool_ ? stream_pool_->take(std::move(fresh))
                                : std::make_shared<const std::vector<uint8_t>>(std::move(fresh));
                            stream_cache_.insert_shared(key, shared, signature(),
                                                        swap_count_);
                            stream.view = std::move(shared);
                        }
                    } else if (const auto* hit = stream_cache_.find(
                                   key, swap_count_, signature)) {
                        stream.data = *hit;
                    } else {
                        decode_into(stream.data);
                        stream_cache_.insert(key, stream.data, signature(),
                                             swap_count_);
                    }
                } else {
                    decode_into(stream.data);
                }
                streams.push_back(std::move(stream));
                continue;
            }
            stream.data.resize(static_cast<size_t>(vertices) *
                               stream.pitch);
            if (narrow) {
                // 16_16_16_16_FLOAT (32) and 8_8_8_8 (26) attributes,
                // expanded to float4 on the CPU.
                const auto half_to_float = [](uint16_t h) {
                    const uint32_t sign = (h >> 15) & 1u;
                    uint32_t exponent = (h >> 10) & 0x1Fu;
                    uint32_t mantissa = h & 0x3FFu;
                    float value;
                    if (exponent == 0) {
                        value = std::ldexp(static_cast<float>(mantissa),
                                           -24);
                    } else if (exponent == 31) {
                        value = mantissa ? std::numeric_limits<float>::quiet_NaN()
                                         : std::numeric_limits<float>::infinity();
                    } else {
                        value = std::ldexp(
                            static_cast<float>(mantissa | 0x400u),
                            static_cast<int>(exponent) - 25);
                    }
                    return sign ? -value : value;
                };
                for (uint32_t vertex = 0; vertex < vertices; ++vertex) {
                    const uint32_t base = source.address +
                                          vertex * source.stride + input.offset;
                    for (uint32_t component = 0; component < 4; ++component) {
                        float value = component == 3 ? 1.0f : 0.0f;
                        if (component >= narrow_n) {
                        } else if (input.data_format == 25) {
                            const uint32_t packed = decode_latte_vertex_word(
                                m1.read32(base, 0), input.endian);
                            const uint32_t bits = component == 3 ? 2u : 10u;
                            const uint32_t shift = component * 10u;
                            const uint32_t mask = (1u << bits) - 1u;
                            const uint32_t raw = (packed >> shift) & mask;
                            const int32_t signed_value =
                                static_cast<int32_t>(raw ^ (1u << (bits - 1))) -
                                static_cast<int32_t>(1u << (bits - 1));
                            value = input.is_signed
                                ? (input.num_format == 0
                                       ? std::max(-1.0f, static_cast<float>(signed_value) /
                                                             static_cast<float>((1u << (bits - 1)) - 1u))
                                       : static_cast<float>(signed_value))
                                : (input.num_format == 0
                                       ? static_cast<float>(raw) / static_cast<float>(mask)
                                       : static_cast<float>(raw));
                        } else if (input.data_format == 32 ||
                                   input.data_format == 16) {
                            value = half_to_float(
                                m1.read16(base + component * 2, 0));
                        } else if (input.data_format == 15 ||
                                   input.data_format == 31) {
                            const uint16_t raw =
                                m1.read16(base + component * 2, 0);
                            if (input.num_format == 0) {
                                value = input.is_signed
                                            ? std::max(-1.0f,
                                                       static_cast<int16_t>(raw) / 32767.0f)
                                            : raw / 65535.0f;
                            } else {
                                value = input.is_signed
                                            ? static_cast<float>(static_cast<int16_t>(raw))
                                            : static_cast<float>(raw);
                            }
                        } else {
                            const uint8_t b =
                                m1.read8(base + component, 0);
                            value = input.num_format == 0
                                        ? (input.is_signed
                                               ? std::max(-1.0f,
                                                          static_cast<int8_t>(b) / 127.0f)
                                               : b / 255.0f)
                                        : (input.is_signed
                                               ? static_cast<float>(static_cast<int8_t>(b))
                                               : static_cast<float>(b));
                        }
                        if (vtx_int_on_ && component < narrow_n &&
                            vertex_attr_is_int(true, input.num_format) &&
                            input.data_format != 32 && input.data_format != 16) {
                            // integer register contents (see gx2_mrt.h)
                            const int32_t as_int = static_cast<int32_t>(value);
                            std::memcpy(&value, &as_int, 4);
                        }
                        std::memcpy(stream.data.data() +
                                        static_cast<size_t>(vertex) * stream.pitch +
                                        component * 4,
                                    &value, 4);
                    }
                }
                streams.push_back(std::move(stream));
                continue;
            }
            for (uint32_t vertex = 0; vertex < vertices; ++vertex) {
                for (uint32_t component = 0; component < components;
                     ++component) {
                    const uint32_t value = decode_latte_vertex_word(
                        m1.read32(
                            source.address + vertex * source.stride +
                                input.offset + component * 4,
                            0),
                        input.endian);
                    std::memcpy(stream.data.data() +
                                    static_cast<size_t>(vertex) * stream.pitch +
                                    component * 4,
                                &value, 4);
                }
            }
            streams.push_back(std::move(stream));
        }
        if (so_gpu_served) ++so_stats_.served_draws;
        if (NWII_CACHED_GETENV("NWIIU_GPU_DRAW_TRACE") != nullptr &&
            state.draw_count <= 20) {
            for (size_t stream_index = 0; stream_index < streams.size();
                 ++stream_index) {
                const auto& stream = streams[stream_index];
                const size_t vertices =
                    std::min<size_t>(4, stream.bytes().size() / stream.pitch);
                for (size_t vertex = 0; vertex < vertices; ++vertex) {
                    std::fprintf(stderr, "GPU-VERT draw#%llu s=%zu v=%zu",
                                 static_cast<unsigned long long>(
                                     state.draw_count),
                                 stream_index, vertex);
                    for (uint32_t component = 0;
                         component < stream.pitch / 4; ++component) {
                        float value{};
                        std::memcpy(&value,
                                    stream.bytes().data() +
                                        vertex * stream.pitch + component * 4,
                                    sizeof(value));
                        std::fprintf(stderr, " %g", value);
                    }
                    std::fputc('\n', stderr);
                }
            }
        }

        std::vector<uint32_t>& indices =
            draw_scratch_on_ && ra_ == nullptr ? draw_scratch_.indices : R.indices_own;
        indices.clear();
        if (prep_skip) {
            // indices come from the record (indices_use below)
        } else if (range_mode) {
            drawprep::expand_primitives(state.last_draw.mode, source_indices,
                                        range_first, prep_triangles_);
            indices = prep_triangles_;
        } else if (drawprep::line_expandable(state.last_draw.mode)) {
            drawprep::expand_lines(state.last_draw.mode, source_indices, 0, indices);
        } else {
            std::vector<int>& triangles = rarena_on_ ? rarena_triangles_ : R.triangles_own;
            triangle_indices_into(state.last_draw.mode, source_indices, triangles);
            indices.reserve(triangles.size());
            for (const int index : triangles) {
                indices.push_back(static_cast<uint32_t>(index));
            }
        }
        // pmstreak NWIIU_INSTANCING=1 (needs INSTANCE_FETCH and VTX_RANGE): draw
        // every instance by expanding them on the CPU (drawprep::deinstance_*).
        if (instancing_on() && range_mode && state.last_draw.instances > 1 &&
            streams.size() == translated.vertex_inputs.size()) {
            const uint32_t n = state.last_draw.instances;
            const uint32_t vcount = max_index - range_first + 1;
            bool any = false;
            for (const auto& input : translated.vertex_inputs)
                any |= instance_rate_input(rates, input.semantic);
            if (any && drawprep::deinstance_fits(n, vcount, indices.size())) {
                const uint32_t count = m1.read32(state.fetch_shader_address + 0x14, 0);
                const std::array<uint32_t, 2> custom{
                    m1.read32(state.fetch_shader_address + 0x18, 0),
                    m1.read32(state.fetch_shader_address + 0x1C, 0)};
                std::vector<uint32_t> divisors(streams.size(), 1);
                for (size_t i = 0; i < streams.size(); ++i) {
                    for (const auto& rate : rates) {
                        if (!rate.instance || rate.semantic != translated.vertex_inputs[i].semantic) continue;
                        const auto divisor = drawprep::instance_divisor(rate.src_sel, count, custom);
                        if (!divisor) return fallback("unsupported-instance-divisor", rate.src_sel);
                        divisors[i] = *divisor;
                    }
                }
                for (size_t i = 0; i < streams.size(); ++i) {
                    const auto& input = translated.vertex_inputs[i];
                    auto& stream = streams[i];
                    if (instance_rate_input(rates, input.semantic)) {
                        const auto& src = state.attribute_buffers[input.buffer];
                        const drawprep::InputFmt fmt{
                            input.data_format, input.offset, input.endian,
                            input.num_format, input.is_signed,
                            vtx_int_on_ && vertex_attr_is_int(true, input.num_format)};
                        const uint32_t available =
                            src.stride == 0 ? 0u : src.size / src.stride;
                        const uint32_t element_count = 1u + (n - 1u) / divisors[i];
                        const auto first = state.last_draw.base_instance;
                        if (first > UINT32_MAX - element_count)
                            return fallback("instance-count-overflow", input.buffer);
                        std::vector<uint8_t> elements(size_t{element_count} * stream.pitch, 0);
                        drawprep::decode_vertices(m1, fmt, src.address, src.stride,
                                                  available, first, element_count, elements.data());
                        stream.data = drawprep::spread_instance_stream(
                            elements, stream.pitch, n, vcount, divisors[i]);
                    } else {
                        stream.data = drawprep::repeat_stream(stream.bytes(), n);
                    }
                    stream.view.reset();
                }
                drawprep::repeat_indices(indices, vcount, n);
                if (++deinstanced_draws_ <= 3 || deinstanced_draws_ % 10000 == 0) {
                    std::fprintf(stderr, "DEINSTANCE draws=%llu swap=%llu instances=%u vertices=%u\n",
                                 static_cast<unsigned long long>(deinstanced_draws_),
                                 static_cast<unsigned long long>(swap_count_), n, vcount);
                }
            }
        }
        cpprof::mark(cpprof::Geometry);
        // nxresolve1: what stage 2 reads (gpu_draw_emit)
        R.translated = &translated;
        R.shader_hash = current_shader_hash_;
        R.prep_rec = prep_rec;
        R.prep_entry = prep_entry;
        R.prep_build = prep_build;
        R.prep_skip = prep_skip;
        R.range_mode = range_mode;
        R.max_index = max_index;
        R.range_first = range_first;
        R.streams = &streams;
        R.indices = &indices;
        R.source_indices = &source_indices;
        if (ra_ != nullptr) ra_seal(state, R);  // the helper may be ahead: copy what lives in S1 tables
        return std::nullopt;
    }
    // nxresolve1: stage 2 of a draw (targets, textures, uniforms, raster, GPU calls) from stage 1's result. Render
    // thread only; reads nothing of S1 state but R (the word on: R may come from the helper).
    bool gpu_draw_emit(const Gx2State& state, Resolved& R, SDL_Texture* software_target,
                       cpprof::DrawScope& cp_draw) {
        const LatteTranslation& translated = *R.translated;
        S2MemoScope s2_memo(*this, R);  // nxresolves2 desc
        if (ra_test_ == 5) {  // NWIIU_NX_RESOLVE_TEST=race: BUG on purpose (TSan control), S1 state without the baton
            static volatile uint64_t sink;
            sink = current_shader_hash_;
        }
        const bool color_writes = gx2_color_writes_enabled(state.cb_color_control);  // as stage 1 computed them
        const uint32_t target_mask = color_writes ? state.cb_target_mask : 0;
        PrepRecord* const prep_rec = R.prep_rec;  // word off only (null with the helper)
        const bool prep_skip = R.prep_skip;
        [[maybe_unused]] const bool range_mode = R.range_mode;
        [[maybe_unused]] uint32_t max_index = R.max_index;
        [[maybe_unused]] uint32_t range_first = R.range_first;
        std::vector<WiiUGpu::VertexStream>& streams = *R.streams;
        std::vector<uint32_t>& indices = *R.indices;
        const std::vector<uint32_t>& source_indices = *R.source_indices;
        const auto fallback = [&](std::string_view reason, uint32_t input_buffer = UINT32_MAX) {
            return draw_fallback(state, reason, input_buffer, so_gpu_draw_, current_live_, R.shader_hash, true);
        };
        const TargetKey output_key =
            target_key(color_surface(state.color_buffers[0].args[0]));
        // pmfix: this draw's depth attachment and active colour set, decided
        // BEFORE the samplers resolve (F1 sample_outputs_, F2 cur_depth_image_).
        cur_depth_image_ = 0;
        if (raster_on_ && gpu_->depth_supported() &&
            state.depth_buffer_address != 0) {
            const auto depth_surface = depth_view_surface(state.depth_buffer_address);
            if (depth_surface.image != 0 && depth_surface.width != 0 &&
                depth_surface.height != 0) {
                const auto decoded = decode_raster_state(
                    state.depth_stencil.args, state.stencil_mask.args,
                    state.polygon_control.args, target_mask, true);
                if (decoded.has_depth) {
                    cur_depth_image_ = depth_surface.image;
                    if (depth_feedback_on_) cur_depth_key_ = target_key(depth_surface);
                }
            }
        }
        MrtPlan mrt_plan;
        uint32_t ps_exports = 0xFFu;
        if (mrt_active_on_) {
            ps_exports = pixel_export_mask(state);
            uint8_t bound = 0;
            for (size_t i = 0; i < state.color_buffers.size() && i < kMrtMaxTargets;
                 ++i) {
                if (state.color_buffers[i].valid &&
                    state.color_buffers[i].args[0] != 0) {
                    bound |= static_cast<uint8_t>(1u << i);
                }
            }
            mrt_plan = plan_mrt(bound, static_cast<uint8_t>(ps_exports),
                                target_mask);
            sample_outputs_.clear();
            // An attached texture still needs a snapshot for sampling when
            // its write mask is zero. Slot 0 is always attached by the host.
            sample_outputs_.push_back(output_key);
            for (unsigned i = 1; i < mrt_plan.count; ++i) {
                if ((mrt_plan.active >> i) & 1u) {
                    sample_outputs_.push_back(
                        target_key(color_surface(state.color_buffers[i].args[0])));
                }
            }
            // depth-only draw without a depth attachment draws nothing
            if (mrt_plan.active == 0 && !raster_on_) {
                return true;
            }
        } else if (visual_trace_active()) {
            ps_exports = pixel_export_mask(state);
        }
        cpprof::mark(cpprof::Plan);
        const bool component_map = latte_rt_comp_map_enabled();
        std::array<uint32_t, kLatteRtCompMapSlots> component_maps;
        if (component_map) component_maps.fill(kLatteCompMapIdentity);
        const bool collect_tags = visual_trace_on_ && visual_trace_active();
        std::vector<SampleTag> sample_tags_local;
        std::vector<SampleTag>& sample_tags =
            draw_scratch_on_ ? draw_scratch_.sample_tags : sample_tags_local;
        sample_tags.clear();
        if (collect_tags) sample_tags.reserve(translated.ps_sampler_slots.size());
        std::vector<WiiUGpu::Texture> vertex_sampled_local;
        std::vector<WiiUGpu::Texture>& vertex_sampled =
            draw_scratch_on_ ? draw_scratch_.vertex_sampled : vertex_sampled_local;
        vertex_sampled.clear();
        vertex_sampled.reserve(translated.vs_sampler_slots.size());
        for (const uint32_t slot : translated.vs_sampler_slots) {
            if (slot >= state.vertex_texture_addresses.size()) {
                return fallback("vertex-sampler-out-of-range", slot);
            }
            // As in the pixel stage, slots used only by conditional shader
            // paths still occupy positions in the host binding layout.
            if (state.vertex_texture_addresses[slot] == 0) {
                vertex_sampled.push_back(gpu_null_texture());
                continue;
            }
            TextureView view(texture_view_, state.vertex_bindings.get(
                slot, state.vertex_texture_addresses[slot]));
            try {
                vertex_sampled.push_back(draw_texture(slot, state.vertex_texture_addresses[slot], &output_key, 0u));
            } catch (const std::exception& error) {
                if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
                    std::fprintf(stderr,
                                 "GPU-FALLBACK draw#%llu VS slot=%u %s\n",
                                 static_cast<unsigned long long>(state.draw_count),
                                 slot, error.what());
                }
                return fallback(error.what());
            }
        }
        std::vector<WiiUGpu::Texture> sampled_local;
        std::vector<WiiUGpu::Texture>& sampled =
            draw_scratch_on_ ? draw_scratch_.sampled : sampled_local;
        sampled.clear();
        sampled.reserve(translated.ps_sampler_slots.size());
        for (const uint32_t slot : translated.ps_sampler_slots) {
            if (slot >= state.pixel_texture_addresses.size()) {
                return fallback("pixel-sampler-out-of-range");
            }
            // The shader layout includes resources from conditional paths.
            // Keep the binding index even if the guest never bound this slot.
            // Like a descriptor with a null image, it reads transparent black.
            if (state.pixel_texture_addresses[slot] == 0) {
                sampled.push_back(gpu_null_texture());
                if (collect_tags) sample_tags.push_back({slot, TexSource::null_texture, 0});
                continue;
            }
            TextureView view(texture_view_, state.pixel_bindings.get(
                slot, state.pixel_texture_addresses[slot]));
            try {
                const uint32_t sampler_address = slot < state.pixel_sampler_addresses.size()
                                                     ? state.pixel_sampler_addresses[slot]
                                                     : 0u;
                sampled.push_back(draw_texture(32 + slot, state.pixel_texture_addresses[slot], &output_key,
                                               sampler_address));
                if (component_map) {
                    capture_rt_component_map(component_maps, slot, last_sample_src_, [&] {
                        return desc_read32(state.pixel_texture_addresses[slot] + 0x84);
                    });
                    rsw_bind(component_maps, slot, sampled.back());  // nxrswview
                }
                if (collect_tags) {
                    sample_tags.push_back({slot, last_sample_src_,
                        desc_read32(state.pixel_texture_addresses[slot] + 0x24)});
                }
            } catch (const std::exception& error) {
                if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
                    const auto value =
                        surface(state.pixel_texture_addresses[slot]);
                    std::fprintf(
                        stderr,
                        "GPU-FALLBACK draw#%llu slot=%u descriptor=%08X "
                        "image=%08X %ux%u pitch=%u size=%u fmt=%X mode=%u %s\n",
                        static_cast<unsigned long long>(state.draw_count),
                        slot, state.pixel_texture_addresses[slot], value.image,
                        value.width, value.height, value.pitch, value.image_size,
                        value.format, value.mode, error.what());
                }
                return fallback(error.what());
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_GPU_DRAW_TRACE") != nullptr &&
            state.draw_count >= 15 && state.draw_count <= 19) {
            for (size_t index = 0; index < sampled.size(); ++index) {
                const auto pixels = gpu_->download(sampled[index]);
                uint8_t max_rgb = 0;
                uint8_t max_alpha = 0;
                size_t colored = 0;
                uint64_t rgb_sum = 0;
                for (size_t offset = 0; offset < pixels.size(); offset += 4) {
                    const auto rgb = std::max(
                        pixels[offset],
                        std::max(pixels[offset + 1], pixels[offset + 2]));
                    max_rgb = std::max(max_rgb, rgb);
                    max_alpha = std::max(max_alpha, pixels[offset + 3]);
                    colored += rgb != 0;
                    rgb_sum += rgb;
                }
                const auto slot = translated.ps_sampler_slots[index];
                const auto descriptor = state.pixel_texture_addresses[slot];
                const auto value = pixel_surface(state, slot);
                std::fprintf(
                    stderr,
                    "GPU-SAMPLE draw#%llu index=%zu slot=%u descriptor=%08X "
                    "image=%08X %ux%u rgb=%u alpha=%u colored=%zu mean=%llu "
                    "first=%u,%u,%u,%u\n",
                    static_cast<unsigned long long>(state.draw_count), index,
                    slot, descriptor, value.image, sampled[index].width,
                    sampled[index].height, max_rgb, max_alpha, colored,
                    static_cast<unsigned long long>(
                        rgb_sum / (pixels.size() / 4)),
                    pixels[0], pixels[1], pixels[2], pixels[3]);
            }
        }
        if (s2_.profile) s2_t_tex_ = resolve::now_ns();  // nxresolves2 profile
        if (cp_draw.active) {
            cpprof::mark(cpprof::Textures);
            cpprof::count(cpprof::SampledSlots, vertex_sampled.size() + sampled.size());
        }
        std::vector<uint32_t> vertex_uniforms_local;
        std::vector<uint32_t> pixel_uniforms_local;
        // nucp S1 NWIIU_UNIFORM_DIRECT: =1 draws from the reused images, =verify
        // builds both, counts differences and draws from the legacy ones.
        const bool uni_direct = uniform_direct_mode_ == unidirect::Mode::On;
        // nxL1A NWIIU_NX_UNIFORM_INPLACE=1: =1 builds into the GPU batch's pooled buffers
        // (kept as the staged copy); own scratch when the pool says no.
        std::vector<uint32_t>* uni_vs_buf = &uni_scratch_vs_;
        std::vector<uint32_t>* uni_ps_buf = &uni_scratch_ps_;
        uni_zero_cur_vs_ = &uni_zero_vs_;
        unidirect::ZeroTails* uni_zero_cur_ps = &uni_zero_ps_;
        if (uni_direct && gpu_ && gpu_->uniform_inplace()) {
            if (auto* b = gpu_->uniform_scratch(0)) { uni_vs_buf = &b->words; uni_zero_cur_vs_ = &b->zero; }
            if (auto* b = gpu_->uniform_scratch(1)) { uni_ps_buf = &b->words; uni_zero_cur_ps = &b->zero; }
        }
        std::vector<uint32_t>& vertex_uniforms = uni_direct ? *uni_vs_buf : vertex_uniforms_local;
        std::vector<uint32_t>& pixel_uniforms = uni_direct ? *uni_ps_buf : pixel_uniforms_local;
        // nxregspan NWIIU_NX_UNIFORM_REGSPAN: register extents of this draw's two banks
        uint32_t regs_vs = regspan::kWhole, regs_ps = regspan::kWhole;
        if (regspan_mode_ != regspan::Mode::Off) {
            const uint32_t vs = regspan::extent(state.uniforms.vertex_words(), regspan_fault_);
            const uint32_t ps = regspan::extent(state.uniforms.pixel_words(), regspan_fault_);
            regspan_census_.add(0, vs);
            regspan_census_.add(1, ps);
            if (regspan_mode_ != regspan::Mode::Profile) regs_vs = vs, regs_ps = ps;
        }
        // nxdrawdirect NWIIU_NX_DD_USED: assemble the register bank only up to the highest c[] vector the shaders read
        size_t asm_vs = regs_vs == regspan::kWhole ? SIZE_MAX : size_t{regs_vs};
        size_t asm_ps = regs_ps == regspan::kWhole ? SIZE_MAX : size_t{regs_ps};
        if (dx_used_on_ && uniform_direct_mode_ == unidirect::Mode::On && regspan_mode_ != regspan::Mode::Verify &&
            (translated.cache_key[0] | translated.cache_key[1]) != 0) [[unlikely]] {
            drawdirect::PairExtent pe = dx_memo_.get(translated.cache_key[0], translated.cache_key[1], [&] {
                return drawdirect::extents_of(translated);
            });
            if (state.stream_out.draw_mask != 0) pe.vs = drawdirect::kBankWords;  // the SO kernel reads the VS image
            asm_vs = drawdirect::assemble_words(asm_vs, pe.vs);
            asm_ps = drawdirect::assemble_words(asm_ps, pe.ps);
            dx_stats_.note(pe.vs, drawdirect::kBankWords, pe.vs == drawdirect::kBankWords);
            dx_stats_.note(pe.ps, drawdirect::kBankWords, pe.ps == drawdirect::kBankWords);
            if (regspan_mode_ == regspan::Mode::On) {  // the ring write follows the shorter extent too
                if (regs_vs != regspan::kWhole) regs_vs = uint32_t(std::min<size_t>(regs_vs, asm_vs));
                if (regs_ps != regspan::kWhole) regs_ps = uint32_t(std::min<size_t>(regs_ps, asm_ps));
            }
        }
        const uint64_t ublock_t0 = ublock_ ? ublock::now_ns() : 0;  // nxublock
        // nxublock step 1: a block-bound stage (ublock_glsl.h) has the layout of a stage without block reads
        // (b[1], no fbN[]): every image / suffix offset below follows it; the blocks are bound instead
        static const std::vector<LatteUniformBlockRef> kUbNoRefs;
        static const std::vector<uint32_t> kUbNoFetch;
        const auto& ub_vrefs = translated.vertex_ubind ? kUbNoRefs : translated.vertex_uniform_blocks;
        const auto& ub_vfetch = translated.vertex_ubind ? kUbNoFetch : translated.vertex_fetch_blocks;
        const auto& ub_prefs = translated.fragment_ubind ? kUbNoRefs : translated.fragment_uniform_blocks;
        const auto& ub_pfetch = translated.fragment_ubind ? kUbNoFetch : translated.fragment_fetch_blocks;
        try {
            if (uniform_direct_mode_ != unidirect::Mode::On) {
                vertex_uniforms_local =
                    gpu_uniforms(state.uniforms.vertex(),
                                 state.vertex_uniform_blocks,
                                 ub_vrefs,
                                 ub_vfetch);
                pixel_uniforms_local =
                    gpu_uniforms(state.uniforms.pixel(),
                                 state.pixel_uniform_blocks,
                                 ub_prefs,
                                 ub_pfetch,
                                 (alpha_test_on() ? 4u : 0u) +
                                     (component_map ? kLatteRtCompMapSlots : 0u));
            }
            if (uniform_direct_mode_ != unidirect::Mode::Off && R.s2_uni && !s2_.verify) {
                // nxresolves2 uni: the helper built both images from this command's captured bytes
                s2_adopt_uniforms(*R.s2, *uni_vs_buf, *uni_zero_cur_vs_, *uni_ps_buf, *uni_zero_cur_ps);
            } else if (uniform_direct_mode_ != unidirect::Mode::Off) {
                gpu_uniforms_direct(*uni_vs_buf, state.uniforms.vertex(),
                                    state.vertex_uniform_blocks,
                                    ub_vrefs,
                                    ub_vfetch, 4u, *uni_zero_cur_vs_, asm_vs);
                gpu_uniforms_direct(*uni_ps_buf, state.uniforms.pixel(),
                                    state.pixel_uniform_blocks,
                                    ub_prefs,
                                    ub_pfetch,
                                    4u + kLatteRtCompMapSlots + kLatteShadowSlots, *uni_zero_cur_ps, asm_ps);
                if (regspan_mode_ == regspan::Mode::Verify) {
                    // the images against the ones built without the word
                    const auto check = [&](const std::vector<uint32_t>& image, std::span<const uint32_t> registers,
                                           std::span<const Gx2UniformBlockState> blocks,
                                           std::span<const LatteUniformBlockRef> refs,
                                           std::span<const uint32_t> fetch) {
                        unidirect::ZeroTails fresh;
                        regspan_ref_.clear();
                        gpu_uniforms_direct(regspan_ref_, registers, blocks, refs, fetch, 0, fresh, registers.size());
                        ++regspan_census_.checked;
                        regspan_census_.bad += image != regspan_ref_;
                    };
                    check(*uni_vs_buf, state.uniforms.vertex(), state.vertex_uniform_blocks, ub_vrefs, ub_vfetch);
                    check(*uni_ps_buf, state.uniforms.pixel(), state.pixel_uniform_blocks, ub_prefs, ub_pfetch);
                }
                if (uniform_direct_mode_ == unidirect::Mode::Verify) {
                    ++uni_verify_draws_;
                    if (uni_scratch_vs_ != vertex_uniforms_local ||
                        uni_scratch_ps_ != pixel_uniforms_local) {
                        if (++uni_verify_bad_ <= 16) {
                            std::fprintf(stderr,
                                         "UNIFORM-DIRECT-MISMATCH swap=%llu draw#=%llu vs=%zu/%zu ps=%zu/%zu\n",
                                         static_cast<unsigned long long>(swap_count_),
                                         static_cast<unsigned long long>(state.draw_count),
                                         uni_scratch_vs_.size(), vertex_uniforms_local.size(),
                                         uni_scratch_ps_.size(), pixel_uniforms_local.size());
                        }
                    }
                }
                if (s2_.verify && R.s2_uni) s2_check_uniforms(*R.s2, *uni_vs_buf, *uni_ps_buf);  // nxresolves2
            }
        } catch (const std::exception& error) {
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
                std::fprintf(stderr, "GPU-FALLBACK draw#%llu %s\n",
                             static_cast<unsigned long long>(state.draw_count),
                             error.what());
            }
            return fallback(error.what());
        }
        if (ublock_) {  // nxublock
            if (ublock_->mode == ublock::Mode::On) {
                if (!ublock_bind_draw(state, translated, vertex_uniforms, pixel_uniforms, ublock_t0))
                    return fallback("ublock-no-gpu-memory");  // nxreview1225
            } else
                ublock_draw(state, translated, vertex_uniforms, pixel_uniforms, ublock_t0);
        }
        if (s2_.profile) s2_t_uni_ = resolve::now_ns();  // nxresolves2 profile
        if (alpha_test_on()) {
            // pmvisual: trailing `at` vector the alpha-test shaders read.
            const bool on = state.alpha_test.valid &&
                            state.alpha_test.args[0] != 0 &&
                            state.alpha_test.args[1] <= 7 && !alpha_off_masked(state);
            if (const char* f = NWII_CACHED_GETENV("NWIIU_ALPHA_LOG_FROM"); f != nullptr) {
                const uint64_t from = std::strtoull(f, nullptr, 10);
                if (state.draw_count >= from && state.draw_count < from + 1500)
                    std::fprintf(stderr, "ALPHA-DRAW draw=%llu ps=%X mask0=%X on=%d func=%u\n",
                                 static_cast<unsigned long long>(state.draw_count),
                                 state.pixel_shader_address, state.cb_target_mask & 0xFu, on ? 1 : 0,
                                 state.alpha_test.args[1]);
            }
            if (const char* v = NWII_CACHED_GETENV("NWIIU_FRAGDEPTH_LOG"); v != nullptr && v[0] == '1') {
                // pm-silhouette: draw-time alpha-test state per PS (Cemu: pre-pass off)
                static std::mutex m;
                static std::set<std::tuple<uint32_t, int, uint32_t, uint32_t>> seen;
                std::lock_guard lock(m);
                const auto key = std::make_tuple(state.pixel_shader_address, on ? 1 : 0,
                                                 state.alpha_test.args[1], state.cb_target_mask & 0xFu);
                if (seen.size() < 256 && seen.insert(key).second)
                    std::fprintf(stderr, "ALPHA-STATE ps=%X on=%d func=%u mask0=%X\n",
                                 state.pixel_shader_address, on ? 1 : 0, state.alpha_test.args[1],
                                 state.cb_target_mask & 0xFu);
            }
            // `at` sits after c[256], b[max(1,blocks)] and the fb arrays:
            // pad to exactly that declared offset first.
            pixel_uniforms.resize(
                4u * (256u +
                      std::max<size_t>(1, ub_prefs.size()) +
                      static_cast<size_t>(latte_fetch_block_vectors(
                          ub_pfetch.size())) *
                          ub_pfetch.size()),
                0u);
            pixel_uniforms.insert(
                pixel_uniforms.end(),
                {std::bit_cast<uint32_t>(
                     on ? static_cast<float>(state.alpha_test.args[1] + 1u)
                        : 0.0f),
                 on ? state.alpha_test.args[2] : 0u, 0u, 0u});
        }
        if (component_map) {
            // wwhd4 NWIIU_RT_COMP_MAP: `uvec4 rsw[4]` after `at` (or after the
            // fetch blocks): the GX2 component select of every pixel slot whose
            // texture is bound straight from the GPU (render target / depth),
            // identity where the upload already applied it.
            const size_t base =
                4u * (256u + std::max<size_t>(1, ub_prefs.size()) +
                      static_cast<size_t>(latte_fetch_block_vectors(
                          ub_pfetch.size())) *
                          ub_pfetch.size()) +
                (alpha_test_on() ? 4u : 0u);
            pixel_uniforms.resize(base, 0u);  // gpu_uniforms never exceeds the declared prefix
            pixel_uniforms.insert(pixel_uniforms.end(), component_maps.begin(),
                                  component_maps.end());
        }
        if (NWII_CACHED_GETENV("NWIIU_GPU_DRAW_TRACE") != nullptr &&
            state.draw_count >= (NWII_CACHED_GETENV("NWIIU_DIAG_LO") ? std::strtoull(NWII_CACHED_GETENV("NWIIU_DIAG_LO"), nullptr, 10) : 265ull) &&
            state.draw_count <= (NWII_CACHED_GETENV("NWIIU_DIAG_HI") ? std::strtoull(NWII_CACHED_GETENV("NWIIU_DIAG_HI"), nullptr, 10) : 270ull)) {
            std::fprintf(stderr,
                         "GPU-DIAG draw#%llu indexed=%u mode=%u count=%u "
                         "index_type=%u index_addr=%08X offset=%u "
                         "vs_regs=%zu vs_uniforms=%zu vs_blocks:",
                         static_cast<unsigned long long>(state.draw_count),
                         state.last_draw.indexed, state.last_draw.mode,
                         state.last_draw.count, state.last_draw.index_type,
                         state.last_draw.indices, state.last_draw.offset,
                         state.uniforms.vertex().size(),
                         vertex_uniforms.size());
            for (size_t block = 0;
                 block < state.vertex_uniform_blocks.size(); ++block) {
                const auto& value = state.vertex_uniform_blocks[block];
                if (value.valid) {
                    std::fprintf(stderr, " [%zu]=%08X+%u", block,
                                 value.address, value.size);
                }
            }
            std::fputc('\n', stderr);
            std::fprintf(stderr, "GPU-DIAG-INDICES draw#%llu",
                         static_cast<unsigned long long>(state.draw_count));
            for (const uint32_t index : source_indices) {
                std::fprintf(stderr, " %u", index);
            }
            std::fputc('\n', stderr);
            for (size_t vector = 0; vector < 16 &&
                                    vector * 4 + 3 < vertex_uniforms.size();
                 ++vector) {
                std::fprintf(stderr, "GPU-DIAG-VS-C draw#%llu c[%zu]=",
                             static_cast<unsigned long long>(state.draw_count),
                             vector);
                for (size_t component = 0; component < 4; ++component) {
                    std::fprintf(stderr, "%s%.8g", component ? "," : "",
                                 as_float(vertex_uniforms[vector * 4 +
                                                         component]));
                }
                std::fputc('\n', stderr);
            }
            for (size_t buffer = 0;
                 buffer < state.attribute_buffers.size(); ++buffer) {
                const auto& attribute = state.attribute_buffers[buffer];
                if (!attribute.valid) {
                    continue;
                }
                std::fprintf(stderr,
                             "GPU-DIAG-ATTR draw#%llu buffer=%zu addr=%08X "
                             "size=%u stride=%u first=",
                             static_cast<unsigned long long>(state.draw_count),
                             buffer, attribute.address, attribute.size,
                             attribute.stride);
                const uint32_t words = std::min<uint32_t>(
                    8, attribute.stride / sizeof(uint32_t));
                for (uint32_t vertex = 0; vertex < 3; ++vertex) {
                    if (vertex * attribute.stride >= attribute.size) {
                        break;
                    }
                    std::fprintf(stderr, " {v%u", vertex);
                    for (uint32_t word = 0; word < words; ++word) {
                        std::fprintf(stderr, " %08X",
                                     mem_.read32(
                                         attribute.address +
                                             vertex * attribute.stride +
                                             word * sizeof(uint32_t),
                                         0));
                    }
                    std::fputc('}', stderr);
                }
                std::fputc('\n', stderr);
            }
            for (const uint32_t slot : translated.ps_sampler_slots) {
                if (slot >= state.pixel_texture_addresses.size()) {
                    continue;
                }
                const uint32_t descriptor =
                    state.pixel_texture_addresses[slot];
                const auto texture = pixel_surface(state, slot);
                std::fprintf(
                    stderr,
                    "GPU-DIAG-TEX draw#%llu slot=%u descriptor=%08X "
                    "image=%08X %ux%u fmt=%08X pitch=%u size=%08X "
                    "mode=%u swizzle=%08X component=%08X\n",
                    static_cast<unsigned long long>(state.draw_count), slot,
                    descriptor, texture.image, texture.width, texture.height,
                    texture.format, texture.pitch, texture.image_size,
                    texture.mode, texture.swizzle, texture.component_map);
            }
            std::fprintf(stderr, "GPU-DIAG-VIEW draw#%llu viewport=",
                         static_cast<unsigned long long>(state.draw_count));
            for (const uint32_t value : state.viewport.args) {
                std::fprintf(stderr, " %08X", value);
            }
            std::fprintf(stderr, " scissor=");
            for (const uint32_t value : state.scissor.args) {
                std::fprintf(stderr, " %08X", value);
            }
            std::fputc('\n', stderr);
        }
        cpprof::mark(cpprof::Uniforms);
        if (!pending_clears_.contains(software_target)) resolve_rgba8_view(output_key);
        auto& output =
            gpu_target(state.color_buffers[0].args[0], software_target);
        if (color_writes && (!mrt_active_on_ || (mrt_plan.active & 1u) != 0)) {
            mark_color_write(output_key, state.color_buffers[0].args[0]);
            note_gpu_write(color_surface(state.color_buffers[0].args[0]).image, state);
        }
        if (const auto clear = pending_clears_.find(software_target);
            clear != pending_clears_.end()) {
            if (visual_trace_active()) {
                std::fprintf(stderr, "VISCLEAR swap=%llu image=%08X rgba=%g,%g,%g,%g\n",
                             static_cast<unsigned long long>(swap_count_), output_key[0],
                             clear->second[0], clear->second[1], clear->second[2], clear->second[3]);
            }
            gpu_->clear(output, clear->second);
            pending_clears_.erase(clear);
        }
        // pmfmt: extra colour targets (MRT) and per-slot GX2 samplers.
        std::vector<WiiUGpu::Texture> mrt_targets_local;
        std::vector<WiiUGpu::Texture>& mrt_targets =
            draw_scratch_on_ ? draw_scratch_.mrt_targets : mrt_targets_local;
        mrt_targets.clear();
        if (rt_formats_on_ && mrt_active_on_) {
            // SDL limits the pass to its smallest attachment. Preserve slot
            // indices with distinct, output-sized targets for masked holes.
            for (unsigned i = 1; i < mrt_plan.count; ++i) {
                if (((mrt_plan.active >> i) & 1u) == 0) {
                    mrt_targets.push_back(mrt_placeholder(output.width, output.height, i));
                    continue;
                }
                const auto descriptor = state.color_buffers[i].args[0];
                resolve_rgba8_view(target_key(color_surface(descriptor)));
                mrt_targets.push_back(gpu_target_unseeded(descriptor));
                const auto surface = color_surface(descriptor);
                mark_color_write(target_key(surface), descriptor);
                note_gpu_write(surface.image, state);
            }
        } else if (rt_formats_on_ && color_writes) {
            for (size_t i = 1; i < state.color_buffers.size(); ++i) {
                const auto& buffer = state.color_buffers[i];
                if (!buffer.valid || buffer.args[0] == 0) {
                    continue;
                }
                mrt_targets.push_back(gpu_target_unseeded(buffer.args[0]));
                mark_color_write(target_key(color_surface(buffer.args[0])), buffer.args[0]);
            }
        }
        // wwhd4 NWIIU_DEPTH_ONLY_PASS: a draw that writes no colour renders at
        // the depth buffer's size (colour placeholder, MRT slots dropped);
        // `pass_output` replaces `output` as the pass target from here on.
        WiiUGpu::Texture pass_output = output;
        if (mrt_active_on_ && raster_on_ && gpu_->depth_supported() &&
            state.depth_buffer_address != 0 && depth_only_pass_enabled()) {
            const auto ds = depth_view_surface(state.depth_buffer_address);
            if (depth_only_pass_resize(true, mrt_plan.active, ds.image != 0, output.width,
                                       output.height, ds.width, ds.height)) {
                pass_output = depth_only_placeholder(ds.width, ds.height, output.format);
                mrt_targets.clear();
                if (++depth_only_passes_ <= 4 || visual_trace_active()) {
                    std::fprintf(stderr,
                                 "DEPTH-ONLY-PASS swap=%llu d=%llu depth=%08X %ux%u colour0 %ux%u\n",
                                 static_cast<unsigned long long>(swap_count_),
                                 static_cast<unsigned long long>(state.draw_count), ds.image,
                                 ds.width, ds.height, output.width, output.height);
                }
            }
        }
        cpprof::mark(cpprof::Targets);
        std::vector<SDL_GPUSampler*> ps_samplers_local;
        std::vector<SDL_GPUSampler*>& ps_samplers =
            draw_scratch_on_ ? draw_scratch_.ps_samplers : ps_samplers_local;
        ps_samplers.clear();
        // Keep the sampler word in draw data. A display list can bind the
        // same shader with different depth comparisons or filter modes.
        static const bool filtered_shadow = latte_sample_c_filtered();
        const bool shadow_state = filtered_shadow && !translated.ps_sampler_slots.empty();
        size_t shadow_base = 0;
        if (shadow_state) {
            shadow_base = 4u * (256u + std::max<size_t>(1, ub_prefs.size()) +
                                latte_fetch_block_vectors(ub_pfetch.size()) *
                                    ub_pfetch.size()) +
                          (alpha_test_on() ? 4u : 0u) +
                          (latte_rt_comp_map_enabled() ? kLatteRtCompMapSlots : 0u);
            pixel_uniforms.resize(shadow_base, 0u);
            // No sampler bound: retain the point LEQUAL fallback.
            pixel_uniforms.resize(shadow_base + kLatteShadowSlots, 3u << 26);
        }
        if (sampler_state_on_) {
            size_t sampler_index = 0;
            for (const uint32_t slot : translated.ps_sampler_slots) {
                const uint32_t tex_levels =
                    sampler_index < sampled.size()
                        ? std::max<uint32_t>(1, sampled[sampler_index].levels)
                        : 1u;
                ++sampler_index;
                SDL_GPUSampler* sampler = nullptr;
                if (slot < state.pixel_sampler_addresses.size() &&
                    state.pixel_sampler_addresses[slot] != 0) {
                    const uint32_t at = state.pixel_sampler_addresses[slot];
                    const auto full = [&](uint32_t a) -> std::pair<uint32_t, SDL_GPUSampler*> {
                        rd32census::Scope rd32_scope(rd32census::kSampler);  // nxsnapspan census tag
                        uint32_t sw[3];  // nxsnapspan: the three sampler words from one lookup
                        snapspan::read_words(
                            a, 3, sw, [&](uint32_t x, uint64_t n) { return mem_.struct_span(x, n); },
                            [&](uint32_t x) { return mem_.read32(x, 0); });
                        const uint32_t w0 = sw[0];
                        auto desc = decode_gx2_sampler(w0, sw[1], sw[2]);
                        clamp_lod_to_levels(desc, tex_levels);  // level 0 (+ GPU mips)
                        // pm-mfx NWIIU_UPSCALE_LOD_BIAS: output-resolution texture detail
                        desc.lod_bias = metalfx::biased_lod(desc.lod_bias, mfx_lod_bias_,
                                                            desc.mip_filter);
                        return {w0, gpu_->sampler_for(desc)};
                    };
                    // nxdeltatex: the 12 sampler bytes from the one source every read32 above uses
                    const auto bytes = [&](uint32_t a) -> const uint8_t* {
                        rd32census::Scope rd32_scope(rd32census::kSampler);  // nxsnapspan census tag
                        if (const uint8_t* p = cap_span(a, drawdeltatex::kSampBytes)) return p;
                        return mem_.live_span(a, drawdeltatex::kSampBytes);
                    };
                    const auto [word0, chosen] = dtex_
                        ? dtex_->sampler<SDL_GPUSampler>(static_cast<uint32_t>(slot), at, tex_levels,
                                                         std::bit_cast<uint32_t>(mfx_lod_bias_), gpu_.get(), bytes,
                                                         full, dtex_mode_ == drawdeltatex::Mode::verify)
                        : full(at);
                    if (shadow_state && slot < kLatteShadowSlots)
                        pixel_uniforms[shadow_base + slot] = word0;
                    sampler = chosen;
                }
                ps_samplers.push_back(sampler);
            }
        }
        if (cp_draw.active) {
            cpprof::mark(cpprof::Samplers);
            cpprof::count(cpprof::SamplerSlots, ps_samplers.size());
        }
        const WiiUGpu::DrawExtras extras{mrt_targets, ps_samplers, state.last_draw.base_instance};
        // pmvisual: NWIIU_VISUAL_TRACE=<lo>-<hi> prints one VISDRAW line per
        // draw while swap_count_ is in [lo, hi] (target / blend / alpha test /
        // every sampled texture with format, mips, tile mode, sampler words).
        if (collect_tags) {
            // pmgrain NWIIU_VISUAL_TRACE_FMT=<hex>: only draws whose colour
            // output 0 has this GX2 format (long windows stay small).
            static const long trace_fmt = [] {
                const char* v = NWII_CACHED_GETENV("NWIIU_VISUAL_TRACE_FMT");
                return v != nullptr ? std::strtol(v, nullptr, 16) : -1L;
            }();
            if (trace_fmt < 0 ||
                 static_cast<long>(color_surface(state.color_buffers[0].args[0]).format) ==
                     trace_fmt) {
                // pmfix: shaders loaded from the shader cache carry no GLSL
                // (diagnostics only, never cached): re-translate once, bypassing
                // the cache, for the dump. Keyed by content hash, file name has
                // the guest addresses.
                if (const char* dir = NWII_CACHED_GETENV("NWIIU_VISUAL_GLSL");
                    dir != nullptr &&
                    dumped_.insert("vg" + std::to_string(R.shader_hash))
                        .second) {
                    std::filesystem::create_directories(dir);
                    LatteTranslation fresh;
                    const LatteTranslation* dump_source = &translated;
                    if (translated.fragment_glsl.empty()) {
                        try {
                            fresh = translate_shader(state, true);
                            dump_source = &fresh;
                        } catch (const std::exception& error) {
                            std::fprintf(stderr, "VISUAL-GLSL retranslate failed: %s\n",
                                         error.what());
                        }
                    }
                    char name[64];
                    std::snprintf(name, sizeof(name), "ps_%08X_vs_%08X",
                                  state.pixel_shader_address,
                                  state.vertex_shader_address);
                    const auto stem = std::filesystem::path(dir) / name;
                    std::ofstream(stem.string() + ".frag") << dump_source->fragment_glsl;
                    std::ofstream(stem.string() + ".vert") << dump_source->vertex_glsl;
                    std::ofstream ub(stem.string() + ".ub", std::ios::binary);
                    ub.write(reinterpret_cast<const char*>(
                                 state.uniforms.pixel().data()),
                             static_cast<std::streamsize>(
                                 state.uniforms.pixel().size() * 4));
                }
                const auto out = color_surface(state.color_buffers[0].args[0]);
                std::fprintf(
                    stderr,
                    "VISDRAW swap=%llu i=%llu d=%llu ps=%08X vs=%08X mode=%u cnt=%u "
                    "out=%08X %ux%u fmt=%X blend0=%08X cc=%08X tm=%08X "
                    "at=%u,%u,%u,%g",
                    static_cast<unsigned long long>(swap_count_),
                    static_cast<unsigned long long>(swap_draw_index(state)),
                    static_cast<unsigned long long>(state.draw_count),
                    state.pixel_shader_address, state.vertex_shader_address,
                    state.last_draw.mode, state.last_draw.count, out.image,
                    out.width, out.height, out.format, state.cb_blend0_control,
                    state.cb_color_control, state.cb_target_mask,
                    state.alpha_test.valid ? 1u : 0u,
                    state.alpha_test.args[0], state.alpha_test.args[1],
                    static_cast<double>(as_float(state.alpha_test.args[2])));
                // v2 (pmfix): every colour slot, depth binding and state, the
                // shader export mask, the active set; field names match the
                // Cemu-side dump (cemudbg) so the two can be diffed per draw.
                {
                    uint8_t bound = 0;
                    std::string mrt;
                    for (size_t i = 0; i < state.color_buffers.size(); ++i) {
                        const auto& cb = state.color_buffers[i];
                        if (!cb.valid || cb.args[0] == 0) {
                            continue;
                        }
                        bound |= static_cast<uint8_t>(1u << i);
                        const auto cs = color_surface(cb.args[0]);
                        char part[96];
                        std::snprintf(part, sizeof(part), " c%zu=%08X/%X/%ux%u",
                                      i, cs.image, cs.format, cs.width,
                                      cs.height);
                        mrt += part;
                    }
                    const auto plan = plan_mrt(
                        bound, static_cast<uint8_t>(ps_exports),
                        state.cb_target_mask);
                    std::fprintf(stderr,
                                 " exp=%02X bound=%02X act=%02X gate=%d mrt=[%s ]",
                                 ps_exports, bound, plan.active,
                                 mrt_active_on_ ? 1 : 0, mrt.c_str());
                    if (state.depth_buffer_address != 0) {
                        const auto ds = surface(state.depth_buffer_address);
                        std::fprintf(stderr, " depth=%08X/%X/%ux%u attached=%d",
                                     ds.image, ds.format, ds.width, ds.height,
                                     cur_depth_image_ != 0 ? 1 : 0);
                        // wwhd3: GX2DepthBuffer view (viewMip, viewFirstSlice,
                        // viewNumSlices) + surface dim / depth
                        const uint32_t db = state.depth_buffer_address;
                        std::fprintf(stderr, " dview=%u,%u,%u ddim=%u,%u dba=%08X",
                                     mem_.read32(db + 0x74, 0), mem_.read32(db + 0x78, 0),
                                     mem_.read32(db + 0x7C, 0), mem_.read32(db, 0),
                                     mem_.read32(db + 0x0C, 0), db);
                    } else {
                        std::fprintf(stderr, " depth=none attached=0");
                    }
                    std::fprintf(stderr, " vin=");
                    std::fprintf(stderr, "inst=%u ", state.last_draw.instances);
                    for (const auto& f : fetch_rates(state))
                        if (f.instance) std::fprintf(stderr, "I%u/s%u;", f.semantic, f.src_sel);
                    std::fprintf(stderr, " ");
                    for (const auto& vi : translated.vertex_inputs) {
                        std::fprintf(stderr, "%u:%u/%u%c@b%u+%u;", vi.semantic,
                                     vi.data_format, vi.num_format,
                                     vi.is_signed ? 's' : 'u', vi.buffer,
                                     vi.offset);
                    }
                    for (const uint32_t block : translated.vertex_fetch_blocks) {
                        if (block < state.vertex_uniform_blocks.size()) {
                            std::fprintf(stderr, " vfb%u=%08X+%u", block,
                                         state.vertex_uniform_blocks[block].address,
                                         state.vertex_uniform_blocks[block].size);
                        }
                    }
                    for (const auto& ref : translated.vertex_uniform_blocks) {
                        if (ref.block < state.vertex_uniform_blocks.size()) {
                            std::fprintf(stderr, " vub%u=%08X+%u:v%u", ref.block,
                                         state.vertex_uniform_blocks[ref.block].address,
                                         state.vertex_uniform_blocks[ref.block].size,
                                         ref.vector);
                        }
                    }
                    for (const auto& ref : translated.fragment_uniform_blocks) {
                        if (ref.block < state.pixel_uniform_blocks.size()) {
                            std::fprintf(stderr, " pub%u=%08X+%u:v%u", ref.block,
                                         state.pixel_uniform_blocks[ref.block].address,
                                         state.pixel_uniform_blocks[ref.block].size,
                                         ref.vector);
                        }
                    }
                    if (const char* pv = NWII_CACHED_GETENV("NWIIU_VISUAL_PUB");
                        pv != nullptr &&
                        std::strtoul(pv, nullptr, 16) == state.pixel_shader_address) {
                        // pmfix2: values of every pixel uniform vector fetched
                        for (const auto& ref : translated.fragment_uniform_blocks) {
                            if (ref.block >= state.pixel_uniform_blocks.size()) continue;
                            const uint32_t a = state.pixel_uniform_blocks[ref.block].address +
                                               ref.vector * 16;
                            // uniform blocks are little-endian words in guest
                            // memory (the upload path swaps): swap, then print
                            // the float and the raw hex word.
                            const std::string text = format_uniform_vector(
                                {mem_.read32(a, 0), mem_.read32(a + 4, 0),
                                 mem_.read32(a + 8, 0), mem_.read32(a + 12, 0)});
                            std::fprintf(stderr, " pv%u.%u=%s", ref.block,
                                         ref.vector, text.c_str());
                        }
                    }
                    std::fprintf(stderr, " ds=");
                    for (size_t i = 0; i < 6; ++i) {
                        std::fprintf(stderr, "%s%X", i ? "," : "",
                                     state.depth_stencil.args[i]);
                    }
                    std::fprintf(stderr, " pc=%X,%X,%X",
                                 state.polygon_control.args[0],
                                 state.polygon_control.args[1],
                                 state.polygon_control.args[2]);
                    {
                        // pmfix2: SPI interface tables. spi= PS input cntl
                        // words, vsout= VS output id words (4 semantics each).
                        const uint32_t nps = std::min<uint32_t>(
                            mem_.read32(state.pixel_shader_address + 16, 0), 32);
                        std::fprintf(stderr, " spi=%u:", nps);
                        for (uint32_t i = 0; i < nps; ++i) {
                            std::fprintf(stderr, "%s%X", i ? "," : "",
                                         mem_.read32(state.pixel_shader_address +
                                                         20 + i * 4, 0));
                        }
                        if (dumped_.insert("pcf" + std::to_string(
                                               state.pixel_shader_address)).second) {
                            // pmfix2: raw CF words of the PS (first sight)
                            const uint32_t sz = mem_.read32(
                                state.pixel_shader_address + 0xA4, 0);
                            const uint32_t pd = gx2_shader_address(
                                mem_, state.pixel_shader_address, 0xA8);
                            std::fprintf(stderr, " pcf=");
                            for (uint32_t o = 0; o < std::min<uint32_t>(sz, 256);
                                 o += 4) {
                                const uint32_t b0 = mem_.read8(pd + o, 0),
                                               b1 = mem_.read8(pd + o + 1, 0),
                                               b2 = mem_.read8(pd + o + 2, 0),
                                               b3 = mem_.read8(pd + o + 3, 0);
                                std::fprintf(stderr, "%08X,",
                                             b0 | b1 << 8 | b2 << 16 | b3 << 24);
                            }
                        }
                        const uint32_t nvs = std::min<uint32_t>(
                            mem_.read32(state.vertex_shader_address + 12, 0), 10);
                        std::fprintf(stderr, " vsout=%u:", nvs);
                        for (uint32_t i = 0; i < nvs; ++i) {
                            std::fprintf(stderr, "%s%08X", i ? "," : "",
                                         mem_.read32(state.vertex_shader_address +
                                                         16 + i * 4, 0));
                        }
                    }
                    if (state.viewport.valid) {
                        std::fprintf(stderr, " vp=%g,%g,%g,%g,%g,%g",
                                     as_float(state.viewport.args[0]),
                                     as_float(state.viewport.args[1]),
                                     as_float(state.viewport.args[2]),
                                     as_float(state.viewport.args[3]),
                                     as_float(state.viewport.args[4]),
                                     as_float(state.viewport.args[5]));
                    }
                    if (state.scissor.valid) {
                        std::fprintf(stderr, " sc=%d,%d,%d,%d",
                                     static_cast<int32_t>(state.scissor.args[0]),
                                     static_cast<int32_t>(state.scissor.args[1]),
                                     static_cast<int32_t>(state.scissor.args[2]),
                                     static_cast<int32_t>(state.scissor.args[3]));
                    }
                }
                for (const uint32_t slot : translated.ps_sampler_slots) {
                    if (slot >= state.pixel_texture_addresses.size() ||
                        state.pixel_texture_addresses[slot] == 0) {
                        continue;
                    }
                    const uint32_t d = state.pixel_texture_addresses[slot];
                    TextureView bound_view(texture_view_, state.pixel_bindings.get(slot, d));
                    const auto t = surface(d);
                    uint32_t sw[3]{};
                    if (slot < state.pixel_sampler_addresses.size() &&
                        state.pixel_sampler_addresses[slot] != 0) {
                        for (uint32_t k = 0; k < 3; ++k) {
                            sw[k] = mem_.read32(
                                state.pixel_sampler_addresses[slot] + 4 * k, 0);
                        }
                    }
                    std::fprintf(
                        stderr,
                        " | s%u %08X %ux%u fmt=%X mips=%u vmips=%u mode=%u "
                        "comp=%08X smp=%08X,%08X,%08X dim=%u,%u vsl=%u,%u",
                        slot, t.image, t.width, t.height, t.format,
                        desc_read32(d + 0x10), desc_read32(d + 0x78),
                        t.mode, t.component_map, sw[0], sw[1], sw[2],
                        desc_read32(d), desc_read32(d + 0x0C),
                        desc_read32(d + 0x7C), desc_read32(d + 0x80));
                    for (const auto& tag : sample_tags) {
                        if (tag.slot != slot) {
                            continue;
                        }
                        std::fprintf(stderr, " src=%s",
                                     std::string(tex_source_name(tag.source)).c_str());
                        if (const auto stamp = gpu_write_stamps_.find(tag.image);
                            stamp != gpu_write_stamps_.end()) {
                            std::fprintf(stderr, " w=%llu.%llu",
                                         static_cast<unsigned long long>(stamp->second.first),
                                         static_cast<unsigned long long>(stamp->second.second));
                        } else {
                            std::fprintf(stderr, " w=-");
                        }
                    }
                }
                std::fputc('\n', stderr);
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_GPU_SOURCE_TRACE") != nullptr &&
            state.draw_count >= 15 && state.draw_count <= 17) {
            std::fprintf(stderr, "GPU-BIND draw#%llu output=%p",
                         static_cast<unsigned long long>(state.draw_count),
                         static_cast<void*>(output.handle));
            for (const auto texture : sampled) {
                std::fprintf(stderr, " sampled=%p",
                             static_cast<void*>(texture.handle));
            }
            std::fputc('\n', stderr);
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            state.draw_count >= 3 && state.draw_count <= 8) {
            for (size_t index = 0; index < sampled.size(); ++index) {
                const auto pixels = gpu_->download(sampled[index]);
                uint8_t max_rgb = 0;
                size_t visible = 0;
                for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
                    const uint8_t rgb = std::max(
                        pixels[i], std::max(pixels[i + 1], pixels[i + 2]));
                    max_rgb = std::max(max_rgb, rgb);
                    visible += rgb != 0;
                }
                const uint32_t slot = translated.ps_sampler_slots[index];
                const auto value =
                    pixel_surface(state, slot);
                std::fprintf(stderr,
                             "GPU-INPUT draw#%llu slot=%u image=%08X %ux%u rgb=%u visible=%zu first=%u,%u,%u,%u\n",
                             static_cast<unsigned long long>(state.draw_count),
                             slot, value.image, sampled[index].width,
                             sampled[index].height, max_rgb, visible,
                             pixels[0], pixels[1], pixels[2], pixels[3]);
            }
            std::fprintf(stderr, "GPU-VREGS draw#%llu",
                         static_cast<unsigned long long>(state.draw_count));
            for (size_t i = 0;
                 i < 16 && i < state.uniforms.vertex().size(); ++i) {
                std::fprintf(stderr, " %08X",
                             state.uniforms.vertex()[i]);
            }
            std::fputc('\n', stderr);
        }
        // blend config for the pipeline key (bit31 = blending
        // enabled, bits 0..29 = CB_BLEND0_CONTROL). NWIIU_BLEND=0 restores the
        // old always-opaque behaviour for A/B tests.
        static const bool blend_enabled_by_env = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_BLEND");
            return v == nullptr || v[0] != '0';
        }();
        // tphd-ingame NWIIU_ROP_BLEND=1: ROP3 OR / AND as a MAX / MIN blend
        // (exact for mask passes; gx2_mrt.h rop_blend_word). Off: copy.
        static const bool rop_blend = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_ROP_BLEND");
            return v != nullptr && v[0] != '\0' && v[0] != '0';
        }();
        const uint32_t legacy_blend_word =
            blend_enabled_by_env && ((state.cb_color_control >> 8) & 1u) != 0
                ? (0x80000000u | (state.cb_blend0_control & 0x3FFFFFFFu))
                : uint32_t{0};
        uint32_t blend_word =
            rop_blend ? rop_blend_word(state.cb_color_control, legacy_blend_word)
                      : legacy_blend_word;
        if (NWII_CACHED_GETENV("NWIIU_BLEND_TRACE") != nullptr) {
            static std::set<uint64_t> seen;
            const uint64_t k = (static_cast<uint64_t>(blend_word) << 32) |
                               state.cb_color_control;
            if (seen.insert(k).second && seen.size() < 64) {
                std::fprintf(stderr,
                             "BLEND-TRACE draw#%llu mode=%u word=%08X blend0=%08X cc=%08X tm=%08X\n",
                             static_cast<unsigned long long>(state.draw_count),
                             state.last_draw.mode, blend_word,
                             state.cb_blend0_control, state.cb_color_control,
                             state.cb_target_mask);
            }
        }
        if (const char* fd = NWII_CACHED_GETENV("NWIIU_FRAG_DUMP");
            fd != nullptr && state.last_draw.mode == std::strtoul(fd, nullptr, 0)) {
            // NWIIU_FRAG_DUMP=<primitive mode> prints the translated GLSL once.
            for (uint32_t blk = 0; blk < state.pixel_uniform_blocks.size(); ++blk)
                if (state.pixel_uniform_blocks[blk].valid && blk == 9) dbg_ub_addr_ = state.pixel_uniform_blocks[blk].address;
            {
                static int ub_dumps = 0;
                if (ub_dumps++ < 3)
                    for (uint32_t blk = 0; blk < state.pixel_uniform_blocks.size(); ++blk)
                        if (state.pixel_uniform_blocks[blk].valid)
                            std::fprintf(stderr, "PS-UBLK draw#%llu blk=%u addr=%08X size=%u\n",
                                         static_cast<unsigned long long>(state.draw_count), blk,
                                         state.pixel_uniform_blocks[blk].address, state.pixel_uniform_blocks[blk].size);
                    if (ub_dumps == 1 && state.pixel_uniform_blocks[9].valid) {
                        std::fprintf(stderr, "PS-UB9 rows:");
                        for (uint32_t i = 0; i < 24; ++i)
                            std::fprintf(stderr, "%s%g", (i % 4) ? " " : " |", std::bit_cast<float>(mem_.read32(state.pixel_uniform_blocks[9].address + i * 4, 0)));
                        std::fputc('\n', stderr);
                    }
            }
            static int pu_dumps = 0;
            if (pu_dumps++ < 12) {
                std::fprintf(stderr, "PS-B draw#%llu size=%zu b:",
                             static_cast<unsigned long long>(state.draw_count),
                             pixel_uniforms.size());
                for (size_t i = 256 * 4; i < 256 * 4 + 12 && i < pixel_uniforms.size(); ++i)
                    std::fprintf(stderr, " %g", std::bit_cast<float>(pixel_uniforms[i]));
                std::fputc('\n', stderr);
            }
            static bool done = false;
            if (!done) {
                done = true;
                std::fprintf(stderr, "FRAG-DUMP draw#%llu\n---VERT---\n%s\n---FRAG---\n%s\n",
                             static_cast<unsigned long long>(state.draw_count),
                             translated.vertex_glsl.c_str(),
                             translated.fragment_glsl.c_str());
            }
        }
        // pmrender step 6 (NWIIU_RASTER_STATE=1): depth attachment, depth /
        // stencil / cull / colour-mask pipeline state, viewport, scissor.
        // seamfable NWIIU_SPECIAL_WINDOW=1: a special-state-0 (fast clear) rect is in
        // window coordinates; move the helper's corner registers to clip space
        // (runtime/special_state.h). Full-target viewport, half-Z (DX clip space).
        bool window_rect = false;
        if (special_window_on_ &&
            specialstate::window_rect_draw(true, state.special_flags, state.last_draw.mode,
                                           state.last_draw.count, state.last_draw.indexed,
                                           state.last_draw.offset, translated.vertex_inputs.size(),
                                           translated.vs_sampler_slots.size())) {
            float in[16]{};
            if (vertex_uniforms.size() >= 16) std::memcpy(in, vertex_uniforms.data(), sizeof in);
            uni_zero_cur_vs_->reset();  // nxzfill: writes inside the image (nxL1A: the pooled one)
            window_rect = specialstate::window_rect_to_clip(
                vertex_uniforms.data(), vertex_uniforms.size(),
                static_cast<float>(pass_output.width), static_cast<float>(pass_output.height));
            if (window_rect && regs_vs != regspan::kWhole) regs_vs = std::max(regs_vs, 16u);  // registers 0..3
            ++(window_rect ? special_window_done_ : special_window_refused_);
            if (unsigned& logged = window_rect ? special_window_logged_[0] : special_window_logged_[1];
                logged < 6) {
                ++logged;
                std::fprintf(stderr,
                             "SPECIAL-STATE 0 window rect %s swap=%llu d=%llu vs=%08X target=%ux%u "
                             "v0=%g,%g,%g,%g v1=%g,%g,%g,%g v2=%g,%g,%g,%g v3=%g,%g,%g,%g\n",
                             window_rect ? "clip" : "refused",
                             static_cast<unsigned long long>(swap_count_),
                             static_cast<unsigned long long>(state.draw_count),
                             state.vertex_shader_address, pass_output.width, pass_output.height,
                             in[0], in[1], in[2], in[3], in[4], in[5], in[6], in[7], in[8], in[9],
                             in[10], in[11], in[12], in[13], in[14], in[15]);
            }
        }
        WiiUGpu::Raster raster_storage;
        const WiiUGpu::Raster* raster = nullptr;
        if (raster_on_ && gpu_->depth_supported()) {
            vertex_uniforms.insert(
                vertex_uniforms.end(),
                {std::bit_cast<uint32_t>(vertex_zmode_value(state.clip_half_z || window_rect)),
                 0u, 0u, 0u});
            if (!build_raster(state, pass_output, target_mask, raster_storage)) {
                return true;  // culled both faces / empty scissor: nothing to draw
            }
            if (window_rect) raster_storage.viewport.reset();  // window coords: whole target
            if (mrt_active_on_) {
                raster_storage.mrt_masks = pack_mrt_write_masks(mrt_plan);
                if (mrt_blend_on()) {  // pmfix3 NWIIU_MRT_BLEND
                    raster_storage.mrt_blend = pack_mrt_blend(
                        state.cb_color_control, state.cb_blend_words,
                        state.cb_blend_set,
                        static_cast<unsigned>(1 + mrt_targets.size()));
                }
                if ((mrt_plan.active & 1u) == 0) {
                    raster_storage.key &= ~(uint64_t{0xF} << 34);  // colour 0 not written
                }
            }
            // wwhd4 NWIIU_POLY_OFFSET: GX2 polygon offset (front, Cemu) as the
            // pipeline's depth bias, carried in the key's blend words 4..6.
            if (poly_offset_enabled() && state.polygon_offset.valid &&
                raster_storage.depth.handle != nullptr) {
                const auto& a = state.polygon_offset.args;
                // tphdgfx NWIIU_POLY_OFFSET=2: constant in the guest depth format's units.
                const float units =
                    poly_offset_mode() == 2 && state.depth_buffer_address != 0
                        ? poly_offset_units(surface(state.depth_buffer_address).format)
                        : kD16ToD32Units;
                const auto bias = host_depth_bias(
                    true, state.polygon_control.args[6] != 0,
                    poly_offset_from_args(std::bit_cast<float>(a[0]), std::bit_cast<float>(a[1]),
                                          std::bit_cast<float>(a[2]), std::bit_cast<float>(a[3]),
                                          std::bit_cast<float>(a[4])),
                    units);
                if (bias && !pack_depth_bias(raster_storage.mrt_blend,
                                             static_cast<unsigned>(1 + mrt_targets.size()),
                                             *bias)) {
                    static bool logged = false;
                    if (!logged) {
                        logged = true;
                        std::fprintf(stderr, "POLY-OFFSET skipped: %zu colour targets\n",
                                     1 + mrt_targets.size());
                    }
                }
            }
            if (metal_alpha_accumulation(target_mask, blend_word, mrt_targets.empty()) &&
                pass_output.format == HostFormat::rgba8 &&
                msl::selected_backend() == msl::Backend::metal) {
                raster_storage.key |= uint64_t{0xF} << 34;
                raster_storage.blend_constant = std::array<float, 4>{};
                blend_word = kPreserveRgbAccumulateAlpha;
            }
            raster = &raster_storage;
        }
        const auto pipeline_key =
            std::tuple{static_cast<uint32_t>(R.shader_hash),
                       static_cast<uint32_t>(R.shader_hash >> 32),
                       blend_word};
        cpprof::mark(cpprof::Raster);
        TargetDumpGroup dump_group;
        const bool dumping =
            target_dump_begin(state, pass_output, mrt_targets, raster, dump_group);
        draw_input_dump(state, translated);
        if (state.last_draw.mode == 0x13 &&
            uses_constant_indexed_rect_shader(translated)) {
            const auto rects = expand_constant_rects(source_indices,
                                                     vertex_uniforms);
            if (!rects.has_value()) {
                return fallback("constant-indexed-rectangle-expansion-failed");
            }
            if (NWII_CACHED_GETENV("NWIIU_RECT_DUMP") != nullptr) {
                static int rect_dumps = 0; // NWIIU_RECT_DUMP=N dumps first N rect draws
                if (rect_dumps++ < std::atoi(NWII_CACHED_GETENV("NWIIU_RECT_DUMP"))) {
                    std::fprintf(stderr,
                                 "RECT-DUMP draw#%llu vs=%08X ps=%08X fs=%08X inputs=%zu streams=%zu\n%s\n---FRAG---\n%s\n",
                                 static_cast<unsigned long long>(state.draw_count),
                                 state.vertex_shader_address,
                                 state.pixel_shader_address,
                                 state.fetch_shader_address,
                                 translated.vertex_inputs.size(), streams.size(),
                                 translated.vertex_glsl.c_str(),
                                 translated.fragment_glsl.c_str());
                    for (size_t r = 0; r < rects->size() && r < 3; ++r) {
                        const auto& q = (*rects)[r];
                        std::fprintf(stderr, "RECT-DUMP rect%zu", r);
                        for (size_t corner = 0; corner < q.size(); ++corner) {
                            const auto& vertex = q[corner];
                            std::fprintf(stderr, " c%zu=pos(", corner);
                            for (size_t component = 0; component < 4;
                                 ++component) {
                                std::fprintf(stderr, "%s%.8g",
                                             component ? "," : "",
                                             as_float(vertex.position[component]));
                            }
                            std::fprintf(stderr, ")vary(");
                            for (size_t component = 0; component < 4;
                                 ++component) {
                                std::fprintf(stderr, "%s%.8g",
                                             component ? "," : "",
                                             as_float(vertex.varying[component]));
                            }
                            std::fputc(')', stderr);
                        }
                        std::fputc('\n', stderr);
                    }
                    std::fprintf(stderr, "\nRECT-DUMP-CONST");
                    for (size_t i = 0; i < 16 && i * 4 + 3 < vertex_uniforms.size(); ++i) {
                        std::fprintf(stderr, " c%zu=%g,%g,%g,%g", i,
                            std::bit_cast<float>(vertex_uniforms[i*4]),
                            std::bit_cast<float>(vertex_uniforms[i*4+1]),
                            std::bit_cast<float>(vertex_uniforms[i*4+2]),
                            std::bit_cast<float>(vertex_uniforms[i*4+3]));
                    }
                    std::fputc('\n', stderr);
                }
            }
            if (NWII_CACHED_GETENV("NWIIU_GPU_DRAW_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "GPU-RECT-EXPAND draw#%llu input=%zu rects=%zu "
                             "shader=constant-indexed\n",
                             static_cast<unsigned long long>(state.draw_count),
                             source_indices.size(), rects->size());
            }
            CostScope submit_cost(render_timing_ ? &render_cost_.submit_ns : nullptr);
            announce_uniform_holes(translated, vertex_uniforms, pixel_uniforms);
            gpu_->draw_rects(pipeline_key, translated, pass_output, streams, *rects,
                             vertex_uniforms, pixel_uniforms, vertex_sampled,
                             sampled, extras, raster);
            if (unirange::enabled()) gpu_->clear_holes();
        } else {
            std::span<const WiiUGpu::VertexStream> streams_use = streams;
            std::span<const uint32_t> indices_use = indices;
            if (prep_skip) {
                // nxresolve1: with the helper, copies taken in stage 1 (the table entry may be gone by now)
                streams_use = ra_ != nullptr ? std::span<const WiiUGpu::VertexStream>(R.rec_streams)
                                             : std::span<const WiiUGpu::VertexStream>(prep_rec->streams);
                indices_use = ra_ != nullptr ? *R.rec_indices : *prep_rec->indices;
                if (ra_ == nullptr) ++prep_draw_.stats().reused;  // else counted in ra_seal
            } else if (prep_rec != nullptr) {
                // verify: the record must equal what the legacy path built.
                bool same = prep_rec->max_index == max_index &&
                            prep_rec->range_first == range_first &&
                            prep_rec->streams.size() == streams.size() &&
                            *prep_rec->indices == indices;
                for (size_t i = 0; same && i < streams.size(); ++i) {
                    const auto& a = prep_rec->streams[i];
                    const auto& b = streams[i];
                    const auto ab = a.bytes(), bb = b.bytes();
                    same = a.location == b.location && a.format == b.format &&
                           a.pitch == b.pitch && ab.size() == bb.size() &&
                           std::equal(ab.begin(), ab.end(), bb.begin());
                }
                auto& st = prep_draw_.stats();
                ++st.verified;
                if (!same) {
                    if (st.mismatched++ < 32) {
                        std::fprintf(stderr,
                                     "PREP-DRAW-MISMATCH kind=geometry swap=%llu draw#=%llu "
                                     "vs=%08X ps=%08X streams=%zu/%zu indices=%zu/%zu\n",
                                     static_cast<unsigned long long>(swap_count_),
                                     static_cast<unsigned long long>(state.draw_count),
                                     state.vertex_shader_address, state.pixel_shader_address,
                                     prep_rec->streams.size(), streams.size(),
                                     prep_rec->indices->size(), indices.size());
                    }
                    prep_draw_bytes_ -= prep_rec->bytes;
                    *prep_rec = PrepRecord{};
                }
            }
            CostScope submit_cost(render_timing_ ? &render_cost_.submit_ns : nullptr);
            announce_uniform_holes(translated, vertex_uniforms, pixel_uniforms);
            // nxrender R3 NWIIU_RESIDENT_INDEX: a reused PREP-DRAW record's indices stay resident on the GPU.
            if (prep_skip && gpu_->resident_index()) gpu_->set_index_owner(ra_ != nullptr ? R.rec_indices : prep_rec->indices);
            if (gpu_->uniform_sparse()) {
                // nxrender R2b (Switch): the zero past each fetch block's bound bytes is not staged / pushed.
                auto hole_of = [](unidirect::Hole h, size_t image_words) {
                    return size_t{h.at} + h.words <= image_words ? h : unidirect::Hole{};
                };
                gpu_->set_uniform_holes(
                    hole_of(unidirect::fetch_hole(state.uniforms.vertex().size(),
                                                  ub_vrefs.size(),
                                                  ub_vfetch,
                                                  state.vertex_uniform_blocks),
                            vertex_uniforms.size()),
                    hole_of(unidirect::fetch_hole(state.uniforms.pixel().size(),
                                                  ub_prefs.size(),
                                                  ub_pfetch,
                                                  state.pixel_uniform_blocks),
                            pixel_uniforms.size()));
            }
            if (regs_vs != regspan::kWhole)
                gpu_->set_uniform_regs(regs_vs, regs_ps, regspan_mode_ == regspan::Mode::Verify);
            if (pkt2_cur_ != nullptr)  // nxdrawpkt slot 4: this site's pipeline, for the draw's first lookup
                gpu_->set_pipe_hint({&pkt2_cur_->p.pipe, &pkt_stats_.pipe, pkt_mode_ == drawpkt::Mode::verify});
            // nxcull NWIIU_NX_DRAW_CULL (draw_cull.h): every target mark above is already done; mode 1
            // skips only the GPU call of a draw proven outside the clip volume.
            if (cull_mode_ != drawcull::Mode::off &&
                cull_draw(state, translated, streams_use, indices_use, raster, pass_output)) {
                gpu_->skip_draw();
            } else {
                gpu_->draw(pipeline_key, translated, pass_output, streams_use, indices_use,
                           vertex_uniforms, pixel_uniforms, vertex_sampled, sampled,
                           extras, raster);
            }
            if (unirange::enabled()) gpu_->clear_holes();
            // Miss path: build the record from what was just drawn (admitted
            // digests only; every stream came through the vertex cache).
            // nxresolve1: with the helper it was built at the end of stage 1 (ra_seal).
            if (ra_ == nullptr) prep_build_record(R, mem_);
        }
        if (dumping) {
            target_dump_end(state, dump_group);
        }
        if ((NWII_CACHED_GETENV("NWIIU_GPU_OUTPUT_TRACE") != nullptr ||
             NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) &&
            state.draw_count <= 40) {
            const auto pixels = gpu_->download(output);
            uint8_t max_rgb = 0;
            uint8_t max_alpha = 0;
            size_t visible = 0;
            for (size_t offset = 0; offset < pixels.size(); offset += 4) {
                max_rgb = std::max(
                    max_rgb,
                    std::max(pixels[offset],
                             std::max(pixels[offset + 1], pixels[offset + 2])));
                max_alpha = std::max(max_alpha, pixels[offset + 3]);
                visible += pixels[offset] != 0 || pixels[offset + 1] != 0 ||
                           pixels[offset + 2] != 0;
            }
            const auto target_value =
                color_surface(state.color_buffers[0].args[0]);
            std::fprintf(
                stderr,
                "GPU-OUTPUT draw#%llu descriptor=%08X image=%08X "
                "rgb=%u alpha=%u visible=%zu\n",
                static_cast<unsigned long long>(state.draw_count),
                state.color_buffers[0].args[0], target_value.image,
                max_rgb, max_alpha, visible);
        }
        return true;
    }    // The software-path verdict of a draw stage 1 or 2 cannot draw (was gpu_draw's fallback lambda). s2 = called
    // by stage 2: with the helper on, the use table is S1 state, so it is updated under the baton.
    bool draw_fallback(const Gx2State& state, std::string_view reason, uint32_t input_buffer, bool& so_gpu,
                   const LiveCommand* live, uint64_t content, bool s2) {
        if (so_gpu) { so_gpu = false; ++so_stats_.read_sites[2]; so_flush(sobatch::Read); }  // yoshidraw2
        // stage 2d: the software path reads whole buffers; this pair's
        // later draws are copied as stage 2c
        if (live_snap_level_ >= 2 && live != nullptr) {
            if (s2 && ra_ != nullptr) {
                RaLock lock(*this);
                live_use_mark_full(state, content);
            } else {
                live_use_mark_full(state, content);
            }
        }
        if (flightrec::on()) {
            flightrec::note_fallback(std::string(reason).c_str(),
                                     state.draw_count);
        }
        if (const char* trace = NWII_CACHED_GETENV("NWIIU_GPU_FALLBACK_TRACE")) {
            // Repeated failures in a loading screen can exhaust the trace
            // before the first interactive scene. Keep diagnostics bounded.
            static thread_local uint32_t reports = 0;
            static thread_local std::set<std::tuple<uint32_t, uint32_t, std::string>> seen;
            if (reports < 128 && (std::string_view(trace) != "unique" ||
                    seen.emplace(state.vertex_shader_address, state.pixel_shader_address,
                                 reason).second)) {
                ++reports;
                std::fprintf(
                    stderr,
                    "GPU-FALLBACK-REASON draw#%llu reason=%.*s "
                    "vs=%08X ps=%08X fs=%08X mode=%u count=%u "
                    "input=%u source=%u/%08X+%u/%u attr0=%u/%08X+%u/%u\n",
                    static_cast<unsigned long long>(state.draw_count),
                    static_cast<int>(reason.size()), reason.data(),
                    state.vertex_shader_address,
                    state.pixel_shader_address,
                    state.fetch_shader_address, state.last_draw.mode,
                    state.last_draw.count, input_buffer,
                    input_buffer < state.attribute_buffers.size()
                        ? state.attribute_buffers[input_buffer].valid
                        : 0,
                    input_buffer < state.attribute_buffers.size()
                        ? state.attribute_buffers[input_buffer].address
                        : 0,
                    input_buffer < state.attribute_buffers.size()
                        ? state.attribute_buffers[input_buffer].size
                        : 0,
                    input_buffer < state.attribute_buffers.size()
                        ? state.attribute_buffers[input_buffer].stride
                        : 0,
                    state.attribute_buffers[0].valid,
                    state.attribute_buffers[0].address,
                    state.attribute_buffers[0].size,
                    state.attribute_buffers[0].stride);
            }
        }
        return false;
    }
    // pm-prepdraw miss path: build the record from what this draw decoded (admitted digests only; every stream came
    // through the vertex cache). Word off: after the GPU draw (as before); nxresolve1 with the helper: at the end of
    // stage 1, so the table (S1 state) is never written by stage 2.
    void prep_build_record(Resolved& R, const RenderMemory& m) {
        const LatteTranslation& translated = *R.translated;
        const bool prep_build = R.prep_build, range_mode = R.range_mode;
        const uint32_t max_index = R.max_index, range_first = R.range_first;
        const std::vector<WiiUGpu::VertexStream>& streams = *R.streams;
        const std::vector<uint32_t>& indices = *R.indices;
        prepdraw::Table<PrepRecord>::Entry* const prep_entry = R.prep_entry;
        if (prep_build && range_mode && !streams.empty() &&
            prep_keys_.size() == streams.size() &&
            streams.size() == translated.vertex_inputs.size()) {
            prepdraw::Table<PrepRecord>::Entry* entry = prep_entry;
            if (entry != nullptr && !entry->payload.built) {
                PrepRecord r;
                r.max_index = max_index;
                r.range_first = range_first;
                r.streams.reserve(streams.size());
                for (size_t i = 0; i < streams.size(); ++i) {
                    WiiUGpu::VertexStream v{streams[i].location, streams[i].format,
                                            streams[i].pitch, {}, streams[i].view};
                    if (v.view == nullptr) {
                        v.view = std::make_shared<const std::vector<uint8_t>>(streams[i].data);
                    }
                    r.bytes += v.view->size();
                    r.streams.push_back(std::move(v));
                    r.spans.emplace_back(prep_keys_[i],
                                         stream_cache_.span_signature(m, prep_keys_[i],
                                                                      swap_count_, false));
                }
                r.indices = std::make_shared<const std::vector<uint32_t>>(indices);
                r.bytes += indices.size() * 4 + sizeof(PrepRecord);
                r.built = true;
                r.serial = ++prep_serial_;
                prep_draw_bytes_ += r.bytes;
                entry->payload = std::move(r);
                ++prep_draw_.stats().built;
            }
        }
    }

    // pmsurf: surface operations the runtime offers before touching guest
    // memory (gx2_runtime.h Gx2SurfaceHook). Runs on the thread that owns
    // the GPU (sync / host-thread dispatch); never installed work in async
    // mode (the runtime checks).
    void install_surface_hook() {
        gx2_.set_surface_hook(
            [this](const Gx2SurfaceOp& op) { return surface_hook(op); });
    }

    bool surface_hook(const Gx2SurfaceOp& op) {
        rd32census::Scope rd32_scope(rd32census::kTarget);  // nxsnapspan census tag
        dtex_command();  // nxdeltatex: a surface op ends the sequence
        // wwhd4: with NWIIU_VISUAL_TRACE, surface copies / depth converts in
        // the traced swaps (image, format, size, dim / depth, mip / slice args).
        if (op.kind == Gx2SurfaceOp::Kind::copy || op.kind == Gx2SurfaceOp::Kind::copy_depth) {
            if (visual_trace_active()) {
                const auto describe = [&](uint32_t d) {
                    if (d == 0) return std::string("-");
                    const auto v = surface(d, false);
                    char text[96];
                    std::snprintf(text, sizeof(text), "%08X/%X/%ux%u/dim%u,%u", v.image,
                                  v.format, v.width, v.height, desc_read32(d),
                                  desc_read32(d + 0x0C));
                    return std::string(text);
                };
                std::fprintf(stderr, "VISOP swap=%llu %s src=%s dst=%s args=%u,%u,%u,%u\n",
                             static_cast<unsigned long long>(swap_count_),
                             op.kind == Gx2SurfaceOp::Kind::copy ? "copy" : "copy_depth",
                             describe(op.a).c_str(), describe(op.b).c_str(), op.color[0],
                             op.color[1], op.color[2], op.color[3]);
            }
        }
        switch (op.kind) {
        case Gx2SurfaceOp::Kind::query:
            if (!gpu_) return false;
            gpu_->set_query(op.query);
            return true;
        case Gx2SurfaceOp::Kind::invalidate:
            readback_for_invalidate(op.mode, op.a, op.b);
            return false;
        case Gx2SurfaceOp::Kind::copy:
            target_dump_event(DumpEvent::surface_copy);
            return gpu_copy_surface(op);
        case Gx2SurfaceOp::Kind::clear: return gpu_clear_skips_fill(op.a);
        case Gx2SurfaceOp::Kind::copy_depth:
            target_dump_event(DumpEvent::depth_copy);
            return gpu_copy_depth(op);
        }
        return false;
    }

    // GX2ClearColor / ClearBuffersEx on a GPU-resident surface: the clear is
    // already a deferred GPU clear (clear()), so the guest RAM fill (5 % of
    // the main thread) is skipped.
    bool gpu_clear_skips_fill(uint32_t descriptor) {
        if (!gpu_copy_on_ || descriptor == 0) {
            return false;
        }
        // Match clear()'s materialized array view. A base lookup loses
        // the layer and can trigger a CPU fill covering the entire array.
        if (color_array_on_ && gpu_ && desc_read32(descriptor) == kGx2SurfaceDim2DArray) {
            const auto view = color_surface(descriptor);
            if (view.color_slice)
                return clear_target_resident(surface_cache_, target_key(view));
        }
        return clear_skips_ram_fill(gpu_copy_on_,
                                    clear_target_resident(surface_cache_, target_key(surface(descriptor))));
    }

    // pmfix NWIIU_DEPTH_COPY=1 (needs RASTER_STATE): GX2ConvertDepthBufferTo-
    // TextureSurface with a GPU-resident depth source copies GPU depth to the
    // destination's GPU depth entry (sampled later by the post effects).
    bool gpu_copy_depth(const Gx2SurfaceOp& op) {
        rd32census::Scope rd32_scope(rd32census::kTarget);  // nxsnapspan census tag
        if (!depth_copy_on_ || !raster_on_ || op.a == 0 || op.b == 0) {
            return false;
        }
        auto source = surface(op.a, false);
        auto destination = surface(op.b, false);
        uint32_t count = 1;
        if (op.kind == Gx2SurfaceOp::Kind::copy_depth) {
            // A GX2DepthBuffer has a view following GX2Surface. Bare surface
            // copies below do not have those fields.
            const uint32_t first = desc_read32(op.a + 0x78);
            count = std::max(1u, desc_read32(op.a + 0x7C));
            if (desc_read32(op.a + 0x74) || op.color[2]) return false;
            const auto select = [&](Surface& value, uint32_t desc, uint32_t layer) {
                if (desc_read32(desc) != kGx2SurfaceDim2DArray)
                    return layer == 0 && count == 1;
                if (!depth_array_enabled()) return false;
                const auto plane = gx2_array_view(value.image, value.image_size,
                    desc_read32(desc + 0x0C), value.swizzle, layer, count);
                if (!plane) return false;
                value.image = plane->image;
                value.image_size = plane->size;
                value.swizzle = plane->swizzle;
                return true;
            };
            if (!select(source, op.a, first) || !select(destination, op.b, op.color[3]))
                return false;
        } else if (op.sub_resource_args) {
            return false;
        }
        if (source.width != destination.width || source.height != destination.height)
            return false;
        const auto layer_at = [](Surface v, uint32_t index) {
            v.image += index * v.image_size;
            v.swizzle = gx2_array_slice_swizzle(v.swizzle, index);
            return v;
        };
        const auto source_for = [&](const Surface& v) -> DepthEntry* {
            const auto id = target_key(v);
            if (pending_depth_clears_.contains(id))
                return &depth_entry(id, v.width, v.height);
            if (auto hit = depth_targets_.find({id, v.width, v.height});
                hit != depth_targets_.end()) return &hit->second;
            // The texture view can use a different format for the same depth.
            for (auto& [key, entry] : depth_targets_) {
                const auto& descriptor = std::get<0>(key);
                if (depth_entry_matches(true, descriptor[0], {descriptor[1], descriptor[2]},
                                        {entry.texture.width, entry.texture.height},
                                        v.image, {v.width, v.height})) return &entry;
            }
            return nullptr;
        };
        // Resolve all inputs before writing. As in gpu_depth_array(), once
        // GPU ownership is established a never-rendered layer starts at far Z.
        DepthEntry* first = source_for(source);
        std::vector<DepthEntry*> inputs;
        if (count > 1) {
            inputs.reserve(count);
            inputs.push_back(first);
            for (uint32_t i = 1; i < count; ++i)
                inputs.push_back(source_for(layer_at(source, i)));
            if (std::none_of(inputs.begin(), inputs.end(), [](auto* p) { return p; }))
                return false;
        } else if (!first) {
            return false;
        }
        // For overlapping slices of the same array, copy in memmove order.
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t index = destination.image > source.image ? count - 1 - i : i;
            const auto src = layer_at(source, index);
            const auto dst = layer_at(destination, index);
            auto* input = count == 1 ? first : inputs[index];
            if (!input) input = &depth_entry(target_key(src), src.width, src.height);
            auto& target = depth_entry(target_key(dst), dst.width, dst.height);
            if (input == &target) continue;  // retain pending clears on in-place transitions
            if (input->pending.pending()) {
                gpu_->clear_depth(input->texture, input->pending);
                input->pending = {};
                ++input->writes;
            }
            target.pending = {};
            ++target.writes;
            gpu_->copy(input->texture, target.texture, stream::CopyWhy::depth_copy);
            if (visual_trace_on_) gpu_write_stamps_[dst.image] = {swap_count_, 0};
        }
        return true;
    }

    // GX2CopySurface with a GPU-resident source: copy GPU texture to GPU
    // texture, create / refresh the destination entry, skip the RAM copy.
    bool gpu_copy_surface(const Gx2SurfaceOp& op) {
        rd32census::Scope rd32_scope(rd32census::kTarget);  // nxsnapspan census tag
        // pmfix NWIIU_DEPTH_COPY: GX2CopySurface of a depth surface (Cemu
        // reference: scene depth -> the texture the lighting pass samples).
        if (depth_copy_on_ && op.a != 0 && op.b != 0 &&
            gx2_is_depth_format(surface(op.a, false).format) && gpu_copy_depth(op)) {
            return true;
        }
        if (!gpu_copy_on_ || op.a == 0 || op.b == 0) {
            return false;
        }
        const auto source = surface(op.a);
        const auto destination = surface(op.b);
        const auto source_key = target_key(source);
        const auto destination_key = target_key(destination);
        resolve_rgba8_view(source_key);
        const auto gpu_source = surface_cache_.gpu_source(source_key);
        CopyRequest request;
        request.enabled = gpu_copy_on_;
        request.source_gpu_valid = gpu_source.has_value();
        request.source_format = source.format;
        request.destination_format = destination.format;
        request.source_width = source.width;
        request.source_height = source.height;
        request.destination_width = destination.width;
        request.destination_height = destination.height;
        request.source_aa = desc_read32(op.a + 0x18);
        request.destination_aa = desc_read32(op.b + 0x18);
        request.sub_resource_args = op.sub_resource_args;
        if (route_copy(request) != CopyRoute::gpu_copy) {
            return false;
        }
        const auto source_texture = gpu_targets_.find(*gpu_source);
        if (source_texture == gpu_targets_.end()) {
            return false;
        }
        flush_gpu_clear(*gpu_source);
        auto destination_texture = gpu_targets_.find(destination_key);
        if (destination_texture == gpu_targets_.end()) {
            destination_texture =
                gpu_targets_
                    .emplace(destination_key, [&] {
                        const auto k = rts(destination.width, destination.height,
                                           destination.format, rtscale::Usage::color);
                        return gpu_->create_target(destination.width, destination.height,
                                                   {}, host_format_of(destination), k.up,
                                                   k.down);
                    }())
                    .first;
        }
        // The copy overwrites everything a deferred clear would have cleared.
        if (const auto software = targets_.find(destination_key);
            software != targets_.end()) {
            pending_clears_.erase(software->second.texture);
        }
        gpu_->copy(source_texture->second, destination_texture->second,
                   stream::CopyWhy::surface_copy);
        surface_cache_.on_gpu_write(destination_key, swap_count_,
                                    kRoleSampled);
        flightrec::rec_verbose(flightrec::EvTexture, destination.image,
                               uint64_t{destination.width} << 32 |
                                   destination.height,
                               destination.format, 7);
        return true;
    }

    void mark_color_write(const TargetKey& key, uint32_t descriptor) {
        rd32census::Scope rd32_scope(rd32census::kTarget);  // nxsnapspan census tag
        uint32_t layers = 0;
        if (key[8] && color_array_on_ && readback_policy_ != ReadbackPolicy::never &&
            desc_read32(descriptor) == kGx2SurfaceDim2DArray &&
            desc_read32(descriptor + 0x74) == 0 && desc_read32(descriptor + 0x18) == 0) {
            layers = desc_read32(descriptor + 0x0C);
        }
        surface_cache_.on_gpu_write(key, swap_count_, kRoleColor, layers);
    }

    // NWIIU_RT_READBACK=invalidate|always: write GPU-resident surfaces back
    // to guest RAM when the guest signals a CPU read. Default (never) writes
    // nothing, like Cemu.
    void readback_for_invalidate(uint32_t mode, uint32_t buffer,
                                 uint32_t size) {
        if (readback_policy_ == ReadbackPolicy::never) {
            return;
        }
        for (const auto& key :
             readback_set(surface_cache_, readback_policy_, mode, buffer,
                          size)) {
            const auto target = gpu_targets_.find(key);
            if (target == gpu_targets_.end()) {
                continue;
            }
            const uint32_t format = std::get<3>(key);
            if (!readback_format_allowed(
                    NWII_CACHED_GETENV("NWIIU_RT_READBACK_FORMATS"), format)) {
                continue;
            }
            if (readback_bytes_per_element(format) == 0) {
                static int logged = 0;
                if (logged++ < 4) {
                    std::fprintf(stderr,
                                 "RT-READBACK skipped: unsupported format %08X image=%08X\n",
                                 format, std::get<0>(key));
                }
                continue;
            }
            const auto range = readback_range(key, *surface_cache_.find(key));
            if (!range) continue;
            flush_gpu_clear(key);
            const auto pixels = gpu_->download(target->second);
            std::vector<uint8_t> image(range->size, 0);
            const uint32_t pitch = std::get<7>(key);
            const uint32_t mode_bits = std::get<5>(key);
            const uint32_t swizzle = range->swizzle;
            // start from the current guest bytes so padding is preserved
            image_.memory.read_bytes(range->image, image, 0);
            if (!encode_surface_pixels(
                    pixels.data(), target->second.width, target->second.height,
                    format, image,
                    [&](uint32_t x, uint32_t y, uint32_t bpe) {
                        return tiled_offset(x, y, pitch, mode_bits, swizzle,
                                            bpe);
                    })) {
                continue;
            }
            gx2_.flush_lazy_scan_overlapping(range->image, range->size);
            image_.memory.write_bytes(range->image, image, 0);
            surface_cache_.on_readback(key);
            flightrec::rec_verbose(flightrec::EvTexture, std::get<0>(key),
                                   uint64_t{std::get<1>(key)} << 32 |
                                       std::get<2>(key),
                                   format, 6);
        }
    }

    // ---- pmrender step 6: depth / raster state --------------------------------
    struct DepthEntry {
        WiiUGpu::Texture texture;
        DepthClear pending;
        // wwhd4 NWIIU_DEPTH_ARRAY: bumped by every depth write / clear / copy
        // into this target (an assembled depth array re-copies a layer when
        // its source serial moved).
        uint64_t writes{};
    };
    using DepthMapKey = std::tuple<TargetKey, uint32_t, uint32_t>;

    // ---- wwhd4 NWIIU_DEPTH_ARRAY: sampled GPU depth arrays --------------------
    // The per-slice GPU depth targets of a 2D array texture descriptor (one
    // pointer per slice, nullptr = never rendered); empty = not a 2D array of
    // GPU depth (gate off, needs NWIIU_TEX_ARRAY + RASTER_STATE + a device
    // that samples depth 2D arrays).
    std::vector<const DepthEntry*> gpu_depth_array_sources(uint32_t descriptor) const {
        std::vector<const DepthEntry*> found;
        if (!depth_array_enabled() || !tex_array_on() || !raster_on_ ||
            descriptor == 0 || desc_read32(descriptor) != kGx2SurfaceDim2DArray ||
            depth_targets_.empty() || !gpu_->depth_array_supported()) {
            return found;
        }
        const Surface value = surface(descriptor);
        const auto slices = gx2_array_slices(value.image, value.image_size,
                                             desc_read32(descriptor + 0x0C),
                                             value.swizzle);
        if (slices.size() < 2) {
            return found;
        }
        found.assign(slices.size(), nullptr);
        bool any = false;
        for (const auto& [key, entry] : depth_targets_) {
            const auto& depth_key = std::get<0>(key);
            for (size_t i = 0; i < slices.size(); ++i) {
                // An array needs equally sized layers. A recycled address can
                // still have an older, larger attachment in the depth cache.
                if (found[i] == nullptr &&
                    depth_entry_matches(true, std::get<0>(depth_key),
                                        {std::get<1>(depth_key), std::get<2>(depth_key)},
                                        {entry.texture.width, entry.texture.height},
                                        slices[i].image, {value.width, value.height})) {
                    found[i] = &entry;
                    any = true;
                }
            }
        }
        if (!any) {
            found.clear();
        }
        return found;
    }
    // Mask / binding predicate (one test for both, like static_array_texture).
    bool gpu_depth_array_slot(uint32_t descriptor) const {
        return !gpu_depth_array_sources(descriptor).empty();
    }
    struct DepthArrayEntry {
        WiiUGpu::Texture texture;
        std::vector<DepthArrayLayerSource> copied;
    };
    // The array texture bound for `descriptor`: every slice's GPU depth target
    // copied into its layer (only layers whose source was written since the
    // last copy). Slices never rendered get a cleared (far) target first.
    std::optional<WiiUGpu::Texture> gpu_depth_array(uint32_t descriptor) {
        const auto found_sources = gpu_depth_array_sources(descriptor);
        if (found_sources.empty()) {
            return std::nullopt;
        }
        // the renderer owns the entries; the lookup above is const for the
        // mask predicate
        std::vector<DepthEntry*> sources;
        sources.reserve(found_sources.size());
        for (const auto* entry : found_sources) {
            sources.push_back(const_cast<DepthEntry*>(entry));
        }
        const Surface value = surface(descriptor);
        const auto slices = gx2_array_slices(value.image, value.image_size,
                                             desc_read32(descriptor + 0x0C),
                                             value.swizzle);
        // size of the slices' GPU targets (= the output they were rendered with)
        uint32_t width = 0, height = 0, scale = 1;
        for (const auto* entry : sources) {
            if (entry != nullptr) {
                width = std::max(width, entry->texture.width);
                height = std::max(height, entry->texture.height);
                scale = entry->texture.scale;
            }
        }
        for (size_t i = 0; i < sources.size(); ++i) {
            if (sources[i] == nullptr) {
                Surface slice = value;
                slice.image = slices[i].image;
                slice.image_size = slices[i].size;
                slice.swizzle = slices[i].swizzle;
                sources[i] = &depth_entry(target_key(slice), width, height);
            }
        }
        const auto key = target_key(value);
        auto found = depth_arrays_.find(key);
        if (found != depth_arrays_.end() &&
            (found->second.texture.width != width ||
             found->second.texture.height != height ||
             found->second.texture.scale != scale ||
             found->second.copied.size() != sources.size())) {
            gpu_->release(found->second.texture);
            depth_arrays_.erase(found);
            found = depth_arrays_.end();
        }
        if (found == depth_arrays_.end()) {
            found = depth_arrays_
                        .emplace(key, DepthArrayEntry{gpu_->create_depth_array(
                                                          width, height,
                                                          static_cast<uint32_t>(sources.size()),
                                                          scale),
                                                      {}})
                        .first;
            if (visual_trace_on_ || ++depth_array_logs_ <= 4) {
                std::fprintf(stderr,
                             "DEPTH-ARRAY swap=%llu image=%08X %ux%u slices=%zu target=%ux%u\n",
                             static_cast<unsigned long long>(swap_count_), value.image,
                             value.width, value.height, sources.size(), width, height);
            }
        }
        std::vector<DepthArrayLayerSource> now(sources.size());
        for (size_t i = 0; i < sources.size(); ++i) {
            if (sources[i]->pending.pending()) {
                gpu_->clear_depth(sources[i]->texture, sources[i]->pending);
                sources[i]->pending = {};
                ++sources[i]->writes;
            }
            now[i] = {reinterpret_cast<uintptr_t>(sources[i]->texture.handle),
                      sources[i]->writes};
        }
        for (const uint32_t layer : depth_array_stale_layers(found->second.copied, now)) {
            gpu_->copy(sources[layer]->texture, found->second.texture,
                       stream::CopyWhy::depth_array, layer);
            ++depth_array_copies_;
        }
        found->second.copied = std::move(now);
        return found->second.texture;
    }

    // GX2ClearDepthStencilEx / ClearBuffersEx: recorded, applied as the load
    // op of the next pass that binds this depth buffer (or when it is
    // sampled). Keyed by the depth surface; no RAM fill exists to skip.
    void depth_clear(const Gx2State& state) {
        const auto& args = state.last_depth_stencil_clear.args;
        if (!raster_on_ || args[0] == 0) {
            return;
        }
        const auto clear = decode_depth_clear(as_float(args[1]), args[2], args[3]);
        ++rt_.clears;
        // wwhd4 NWIIU_DEPTH_ARRAY: a view of a 2D array clears its slices only.
        const auto view = depth_view_slices(args[0]);
        const uint32_t count = view.sliced() ? view.count : 1u;
        for (uint32_t i = 0; i < count; ++i) {
            const auto key = target_key(
                view.sliced() ? depth_slice_surface(args[0], view.first + i)
                              : surface(args[0]));
            auto& pending = pending_depth_clears_[key];
            pending = merge_depth_clear(pending, clear);
        }
    }

    // wwhd4 NWIIU_DEPTH_ARRAY: the slices a GX2DepthBuffer view covers
    // (viewFirstSlice 0x78, viewNumSlices 0x7C of a dim-5 surface).
    Gx2ViewSlices depth_view_slices(uint32_t descriptor) const {
        rd32census::Scope rd32_scope(rd32census::kTarget);  // nxsnapspan census tag
        if (descriptor == 0 || !depth_array_enabled()) {
            return {};
        }
        return gx2_view_slices(true, desc_read32(descriptor),
                               desc_read32(descriptor + 0x0C),
                               desc_read32(descriptor + 0x78),
                               desc_read32(descriptor + 0x7C));
    }
    // Slice `slice` of a 2D array surface as its own surface (the memory a
    // GPU target for it is keyed by); the whole surface when it does not split.
    Surface depth_slice_surface(uint32_t descriptor, uint32_t slice) const {
        Surface value = surface(descriptor);
        const auto slices = gx2_array_slices(value.image, value.image_size,
                                             desc_read32(descriptor + 0x0C),
                                             value.swizzle);
        if (slice < slices.size()) {
            value.image = slices[slice].image;
            value.image_size = slices[slice].size;
            value.swizzle = slices[slice].swizzle;
        }
        return value;
    }
    // The surface a depth buffer view renders into: its first slice when the
    // view is a slice of a 2D array (gate on), else the whole surface.
    Surface depth_view_surface(uint32_t descriptor) const {
        const auto view = depth_view_slices(descriptor);
        return view.sliced() ? depth_slice_surface(descriptor, view.first)
                             : surface(descriptor);
    }

    DepthEntry& depth_entry(const TargetKey& key, uint32_t width,
                            uint32_t height) {
        const DepthMapKey map_key{key, width, height};
        auto found = depth_targets_.find(map_key);
        if (found == depth_targets_.end()) {
            found = depth_targets_
                        .emplace(map_key,
                                 DepthEntry{[&] {
                                                const auto k = rts(width, height, std::get<3>(key),
                                                                   rtscale::Usage::depth);
                                                return gpu_->create_depth_target(
                                                    width, height, k.up, k.down);
                                            }(),
                                            fresh_depth_clear()})
                        .first;
        }
        if (const auto pending = pending_depth_clears_.find(key);
            pending != pending_depth_clears_.end()) {
            found->second.pending =
                merge_depth_clear(found->second.pending, pending->second);
            pending_depth_clears_.erase(pending);
        }
        return found->second;
    }

    // NWIIU_ALPHA_OFF_MASKED=1 (diagnostic): treat colour-masked draws (depth
    // pre-passes) as alpha-test off. pm-silhouette: Cemu's C1 pre-pass draws
    // have SX_ALPHA_TEST_CONTROL enable off; ours alpha-test.
    static bool alpha_off_masked(const Gx2State& state) {
        static const bool on = [] {
            const char* v = std::getenv("NWIIU_ALPHA_OFF_MASKED");
            return v != nullptr && v[0] == '1';
        }();
        return on && (state.cb_target_mask & 0xFu) == 0;
    }

    // nxalphafold step 0 NWIIU_NX_EZ_CENSUS=1 (counters only, default off) and NWIIU_NX_ALPHA_FOLD=verify: per
    // 300-swap window, draws with a depth target split by depth test / write and alpha-off (bit 56, or would be
    // with the word on), and `ez_bad` (verify: alpha-off pipeline but a live alpha compare pushed). Line `nxez:`.
    static bool ez_census_on() {
        static const bool on = [] {
            const char* v = std::getenv("NWIIU_NX_EZ_CENSUS");
            return v != nullptr && v[0] == '1';
        }();
        return on;
    }
    struct EzCensus {
        uint64_t window = 0, draws = 0, depth = 0, dtest = 0, dwrite = 0, af = 0, af_depth = 0, af_dtw = 0,
                 ez_bad = 0, ez_bad_total = 0;
    } ez_;
    void ez_census(const Gx2State& state, const RasterState& decoded, uint64_t key, bool masked, nxaf::Mode afm) {
        const uint64_t w = swap_count_ / 300;
        if (w != ez_.window) {
            if (ez_.draws != 0)
                std::fprintf(stderr,
                             "nxez: swap=%llu draws=%llu depth=%llu dtest=%llu dwrite=%llu alpha_off=%llu "
                             "alpha_off_depth=%llu alpha_off_test_write=%llu word=%d ez_bad=%llu ez_bad_total=%llu\n",
                             static_cast<unsigned long long>(swap_count_), static_cast<unsigned long long>(ez_.draws),
                             static_cast<unsigned long long>(ez_.depth), static_cast<unsigned long long>(ez_.dtest),
                             static_cast<unsigned long long>(ez_.dwrite), static_cast<unsigned long long>(ez_.af),
                             static_cast<unsigned long long>(ez_.af_depth),
                             static_cast<unsigned long long>(ez_.af_dtw), static_cast<int>(afm),
                             static_cast<unsigned long long>(ez_.ez_bad),
                             static_cast<unsigned long long>(ez_.ez_bad_total));
            const uint64_t total = ez_.ez_bad_total;
            ez_ = EzCensus{};
            ez_.window = w;
            ez_.ez_bad_total = total;
        }
        ++ez_.draws;
        // census without the word: count what the word WOULD fold
        const bool af = afm != nxaf::Mode::off
                            ? (key & kRasterKeyAlphaOff) != 0
                            : nxaf::sets_alpha_off(nxaf::Mode::on, latte_alpha_test_enabled(),
                                                   alpha_test_folds(state.alpha_test.valid, state.alpha_test.args[0],
                                                                    state.alpha_test.args[1]),
                                                   masked);
        ez_.depth += decoded.has_depth;
        ez_.dtest += decoded.has_depth && decoded.depth_test;
        ez_.dwrite += decoded.has_depth && decoded.depth_write;
        ez_.af += af;
        ez_.af_depth += af && decoded.has_depth;
        ez_.af_dtw += af && decoded.has_depth && decoded.depth_test && decoded.depth_write;
        if (afm == nxaf::Mode::verify &&
            nxaf::ez_bad(key | (uint64_t{1} << 63), state.alpha_test.valid, state.alpha_test.args[0],
                         state.alpha_test.args[1], masked)) {
            ++ez_.ez_bad;
            ++ez_.ez_bad_total;
        }
    }

    // Fills `out`; false = the draw rasterises nothing.
    bool build_raster(const Gx2State& state, const WiiUGpu::Texture& output,
                      uint32_t target_mask, WiiUGpu::Raster& out) {
        bool depth_bound = false;
        TargetKey depth_key{};
        uint32_t depth_image = 0;
        if (state.depth_buffer_address != 0) {
            const auto depth_surface = depth_view_surface(state.depth_buffer_address);
            depth_bound = depth_surface.image != 0 && depth_surface.width != 0 &&
                          depth_surface.height != 0;
            depth_key = target_key(depth_surface);
            depth_image = depth_surface.image;
        }
        const auto decoded = decode_raster_state(
            state.depth_stencil.args, state.stencil_mask.args,
            state.polygon_control.args, target_mask, depth_bound);
        const bool lines = draws_lines(state.last_draw.mode);
        if (decoded.cull_all && !lines) {  // face culling never removes lines
            return false;
        }
        out.key = pack_raster_key(decoded);
        if (lines) {
            out.key |= kRasterKeyLines;
        }
        if (alpha_test_on() && latte_alpha_fold_enabled() &&
            (alpha_test_folds(state.alpha_test.valid, state.alpha_test.args[0],
                              state.alpha_test.args[1]) ||
             alpha_off_masked(state))) {
            out.key |= kRasterKeyAlphaOff;
        }
        // nxalphafold NWIIU_NX_ALPHA_FOLD=1|verify (Switch early-Z, default off): the same bit, without changing the
        // GLSL; the pipeline then asks the shim for the `.af` DKSH variant (wiiu_gpu.h). Off: the key is untouched.
        if (const auto afm = nxaf::mode(); afm != nxaf::Mode::off) {
            const bool masked = alpha_off_masked(state);
            if (nxaf::sets_alpha_off(afm, latte_alpha_test_enabled(),
                                     alpha_test_folds(state.alpha_test.valid, state.alpha_test.args[0],
                                                      state.alpha_test.args[1]),
                                     masked))
                out.key |= kRasterKeyAlphaOff;
            ez_census(state, decoded, out.key, masked, afm);
        } else if (ez_census_on()) {
            ez_census(state, decoded, out.key, alpha_off_masked(state), afm);
        }
        if (NWII_CACHED_GETENV("NWIIU_RASTER_TRACE") != nullptr) {
            ++rt_.draws;
            rt_.depth += decoded.has_depth;
            rt_.test += decoded.depth_test;
            rt_.write += decoded.depth_write;
            rt_.stencil += decoded.stencil_test;
            rt_.cull += decoded.cull != 0;
            rt_.mask_partial += decoded.color_mask != 0xF;
            rt_.half_z += state.clip_half_z;
            if (rt_.draws % 2000 == 0) {
                std::fprintf(stderr,
                             "RASTER-TRACE draws=%llu depth=%llu test=%llu write=%llu stencil=%llu cull=%llu "
                             "mask!=F=%llu halfz=%llu viewport=%llu scissor=%llu depth_tex=%zu depth_clears=%llu\n",
                             (unsigned long long)rt_.draws, (unsigned long long)rt_.depth,
                             (unsigned long long)rt_.test, (unsigned long long)rt_.write,
                             (unsigned long long)rt_.stencil, (unsigned long long)rt_.cull,
                             (unsigned long long)rt_.mask_partial, (unsigned long long)rt_.half_z,
                             (unsigned long long)rt_.viewport, (unsigned long long)rt_.scissor,
                             depth_targets_.size(), (unsigned long long)rt_.clears);
            }
        }
        out.stencil_ref = static_cast<uint8_t>(state.stencil_mask.args[2]);
        // wwhd5 NWIIU_BLEND_CONSTANT: CONSTANT_COLOR blend factors read the
        // game's GX2SetBlendConstantColor (Wind Waker HD's bloom upsamples
        // weight the accumulated level by it); before, SDL's pass default.
        if (blend_constant_enabled() && state.blend_constant.valid) {
            out.blend_constant = std::array<float, 4>{
                as_float(state.blend_constant.args[0]), as_float(state.blend_constant.args[1]),
                as_float(state.blend_constant.args[2]), as_float(state.blend_constant.args[3])};
        }
        out.viewport = decode_viewport(state.viewport.valid, state.viewport.args,
                                       output.width, output.height);
        out.scissor = decode_scissor(state.scissor.valid, state.scissor.args,
                                     output.width, output.height);
        rt_.viewport += out.viewport.has_value();
        rt_.scissor += out.scissor.has_value();
        if (out.scissor && (out.scissor->w == 0 || out.scissor->h == 0)) {
            return false;
        }
        if (decoded.has_depth) {
            auto& entry = depth_entry(depth_key, output.width, output.height);
            out.depth = entry.texture;
            if (decoded.depth_write && depth_bound) {
                note_gpu_write(depth_image, state);
            }
            if ((decoded.depth_write && depth_bound) || entry.pending.pending()) {
                ++entry.writes;
            }
            out.clear = entry.pending;
            entry.pending = {};
            bound_depth_ = out.depth.handle;
        } else {
            bound_depth_ = nullptr;
        }
        return true;
    }

    // A depth surface sampled as a texture (post effects: fog, DoF, outlines)
    // reads the GPU depth, not stale guest RAM. Not while it is the depth
    // attachment of the current draw (feedback), and only for a surface that
    // was rendered here.
    std::optional<WiiUGpu::Texture> gpu_sampled_depth(const Surface& value) {
        if (!raster_on_ || value.image == 0) {
            return std::nullopt;
        }
        const bool feedback = depth_feedback_matches(
            depth_feedback_on_, cur_depth_image_, {cur_depth_key_[1], cur_depth_key_[2]},
            value.image, {value.width, value.height});
        // A depth clear can precede the first draw in the pass. Consume it
        // before the snapshot, even if the attachment has not been created.
        if (feedback && pending_depth_clears_.contains(cur_depth_key_))
            depth_entry(cur_depth_key_, value.width, value.height);
        for (auto& [key, entry] : depth_targets_) {
            const auto& depth_key = std::get<0>(key);
            if (feedback && depth_key != cur_depth_key_) continue;
            if (!depth_entry_matches(depth_fix_on_ || feedback, std::get<0>(depth_key),
                                     {std::get<1>(depth_key), std::get<2>(depth_key)},
                                     {entry.texture.width, entry.texture.height},
                                     value.image, {value.width, value.height})) {
                continue;
            }
            // pmfix F2 (NWIIU_DEPTH_SAMPLE_FIX): decided from THIS draw's depth
            // attachment (cur_depth_image_, set before the samplers resolve),
            // never from the previous draw's bound_depth_, and a surface with
            // a GPU depth entry never falls back to stale guest RAM.
            const auto path = depth_sample_path(
                depth_fix_on_ || feedback, true,
                cur_depth_image_ != 0 && cur_depth_image_ == value.image,
                entry.texture.handle == bound_depth_);
            if (path == DepthSamplePath::ram_upload) {
                continue;
            }
            if (entry.pending.pending()) {
                gpu_->clear_depth(entry.texture, entry.pending);
                entry.pending = {};
                ++entry.writes;
            }
            if (path == DepthSamplePath::gpu_bind) {
                // nxtexkey: offer the outcome to the packet slot. Only with the fix on (then gpu_bind depends on
                // nothing but cur_depth_image_ != image, which the slot checks per draw), never for feedback.
                if (pkt_probe_ != nullptr && pkt_bytekey_ != drawpkt::ByteKey::off && depth_fix_on_ && !feedback)
                    [[unlikely]]
                    *pkt_probe_ = {true, &entry.texture, {}, value, TexSource::depth_gpu, true, &entry};
                return entry.texture;
            }
            auto snapshot = depth_snapshots_.find(key);
            if (snapshot != depth_snapshots_.end() &&
                (snapshot->second.width != entry.texture.width ||
                 snapshot->second.height != entry.texture.height)) {
                gpu_->release(snapshot->second);
                depth_snapshots_.erase(snapshot);
                snapshot = depth_snapshots_.end();
            }
            if (snapshot == depth_snapshots_.end()) {
                snapshot = depth_snapshots_
                               .emplace(key, gpu_->create_depth_target(
                                                 entry.texture.width,
                                                 entry.texture.height,
                                                 entry.texture.scale,
                                                 entry.texture.down))
                               .first;
            }
            gpu_->copy(entry.texture, snapshot->second, stream::CopyWhy::depth_snapshot);
            return snapshot->second;
        }
        return std::nullopt;
    }

    // A fast clear is deferred until the next draw on the target; anything
    // that reads the GPU texture first must apply it (RAM is not filled for
    // GPU-resident surfaces, plan step 4/5).
    void flush_gpu_clear(const TargetKey& key) {
        const auto software = targets_.find(key);
        const auto gpu = gpu_targets_.find(key);
        if (software == targets_.end() || gpu == gpu_targets_.end()) {
            return;
        }
        if (const auto clear = pending_clears_.find(software->second.texture);
            clear != pending_clears_.end()) {
            gpu_->clear(gpu->second, clear->second);
            pending_clears_.erase(clear);
        }
    }

    // yoshicolour NWIIU_SPECIAL_STATE=1 (runtime/special_state.h): census of
    // draws under special states; a state-8 (clear colour as depth) draw is a
    // full-surface clear of every host colour target at the bound depth image
    // to pixel uniform register 0. Returns true when the draw was consumed.
    bool special_state_draw(const Gx2State& state) {
        special_census_.add(state.special_flags);
        if (const auto lines = special_census_.lines(swap_count_); !lines.empty()) {
            for (const auto& line : lines) std::fprintf(stderr, "%s\n", line.c_str());
            std::fprintf(stderr,
                         "SPECIAL-STATE 8 totals swap=%llu draws=%llu targets_cleared=%llu created=%llu "
                         "alias_depth_dropped=%llu\n",
                         static_cast<unsigned long long>(swap_count_),
                         static_cast<unsigned long long>(special_clears_),
                         static_cast<unsigned long long>(special_targets_cleared_),
                         static_cast<unsigned long long>(special_created_),
                         static_cast<unsigned long long>(special_unaliased_));
            if (special_window_on_) {
                std::fprintf(stderr, "SPECIAL-STATE 0 window totals swap=%llu clip=%llu refused=%llu\n",
                             static_cast<unsigned long long>(swap_count_),
                             static_cast<unsigned long long>(special_window_done_),
                             static_cast<unsigned long long>(special_window_refused_));
            }
        }
        if (specialstate::draw_action(true, state.special_flags) !=
            specialstate::DrawAction::clear_as_depth) {
            return false;
        }
        const uint32_t depth_image = state.depth_buffer_address != 0
            ? depth_view_surface(state.depth_buffer_address).image : 0u;
        const auto value = specialstate::clear_value(state.uniforms.pixel().data(),
                                                     state.uniforms.pixel_valid());
        target_dump_event(DumpEvent::clear);
        std::vector<specialstate::TargetRef> refs;
        std::vector<TargetKey> keys;
        for (const auto& [key, texture] : gpu_targets_) {
            refs.push_back({key[0], key[1], key[2], key[8]});
            keys.push_back(key);
        }
        for (const auto& [key, software] : targets_) {
            if (gpu_targets_.contains(key)) continue;
            refs.push_back({key[0], key[1], key[2], key[8]});
            keys.push_back(key);
        }
        auto picks = specialstate::clear_targets(depth_image, refs);
        // No host target at that base yet: the legacy path would have created
        // one from the bound alias colour buffer (its draw); create it and clear.
        const uint32_t cb0 = state.color_buffers[0].valid ? state.color_buffers[0].args[0] : 0u;
        const auto bound = cb0 != 0 ? color_surface(cb0) : Surface{};
        if (picks.empty() && gpu_ &&
            specialstate::create_from_bound(depth_image, bound.image, bound.color_slice,
                                            bound.width, bound.height)) {
            gpu_target_unseeded(cb0);
            keys.push_back(target_key(bound));
            picks.push_back(keys.size() - 1);
            ++special_created_;
        }
        ++special_clears_;
        for (const size_t i : picks) {
            const auto& key = keys[i];
            const auto software = targets_.find(key);
            if (const auto gpu = gpu_targets_.find(key); gpu != gpu_targets_.end() && gpu_) {
                if (software != targets_.end()) pending_clears_.erase(software->second.texture);
                gpu_->clear(gpu->second, value);
                mark_color_write(key, 0);
            } else if (software != targets_.end()) {
                pending_clears_[software->second.texture] = value;
            }
            ++rt_.clears;
            ++special_targets_cleared_;
            if (special_logged_ < 4) {
                ++special_logged_;
                std::fprintf(stderr, "SPECIAL-STATE 8 clear image=%08X %ux%u value=%g,%g,%g,%g\n",
                             key[0], key[1], key[2], value[0], value[1], value[2], value[3]);
            }
        }
        if (picks.empty() && special_noop_logged_ < 4) {
            ++special_noop_logged_;
            std::fprintf(stderr, "SPECIAL-STATE 8 no colour target image=%08X (no-op)\n",
                         depth_image);
        }
        if (visual_trace_active()) {
            std::fprintf(stderr, "VISSPECIAL8 swap=%llu d=%llu image=%08X targets=%zu\n",
                         static_cast<unsigned long long>(swap_count_),
                         static_cast<unsigned long long>(state.draw_count), depth_image,
                         picks.size());
        }
        return true;
    }
    // The helper leaves its colour-as-depth alias bound: a later draw whose
    // depth image is also one of its colour images gets no depth attachment
    // (it would depth-test against a stale host depth texture). Returns the
    // unaliased copy, or nullptr when the draw is not aliased.
    const Gx2State* special_state_unalias(const Gx2State& state) {
        if (state.depth_buffer_address == 0) return nullptr;
        std::array<uint32_t, 8> images{};
        size_t count = 0;
        for (const auto& buffer : state.color_buffers) {
            if (buffer.valid && buffer.args[0] != 0) images[count++] = color_surface(buffer.args[0]).image;
        }
        const uint32_t depth_image = depth_view_surface(state.depth_buffer_address).image;
        if (!specialstate::depth_aliases_color(true, depth_image, images.data(), count)) return nullptr;
        if (!special_unalias_) special_unalias_ = std::make_unique<Gx2State>();
        *special_unalias_ = state;
        special_unalias_->depth_buffer_address = 0;
        if (++special_unaliased_ <= 4) {
            std::fprintf(stderr, "SPECIAL-STATE alias depth dropped image=%08X d=%llu\n",
                         depth_image, static_cast<unsigned long long>(state.draw_count));
        }
        return special_unalias_.get();
    }

    void clear(const Gx2State& state) {
        const auto descriptor = state.last_color_clear.args[0];
        if (color_array_on_ && gpu_ && desc_read32(descriptor) == kGx2SurfaceDim2DArray) {
            const auto value = color_surface(descriptor);
            if (value.color_slice) {
                // An array sample can follow a clear without another draw.
                // Materialize the clear and advance just this layer's version.
                auto& slice = gpu_target_unseeded(descriptor);
                gpu_->clear(slice, {as_float(state.last_color_clear.args[1]),
                                    as_float(state.last_color_clear.args[2]),
                                    as_float(state.last_color_clear.args[3]),
                                    as_float(state.last_color_clear.args[4])});
                mark_color_write(target_key(value), descriptor);
                return;
            }
        }
        auto& output = target(descriptor);
        // GX2 fast clears only touch CMASK metadata; the color data stays
        // intact until rendering resumes. Defer the clear to the next draw
        // on this target so scan copies read the completed frame.
        if (readback_policy_ != ReadbackPolicy::never) {
            surface_cache_.on_pending_clear(target_key(color_surface(descriptor)));
        }
        pending_clears_[output.texture] = {
            as_float(state.last_color_clear.args[1]),
            as_float(state.last_color_clear.args[2]),
            as_float(state.last_color_clear.args[3]),
            as_float(state.last_color_clear.args[4]),
        };
    }

    void apply_pending_clear(SDL_Texture* texture) {
        const auto pending = pending_clears_.find(texture);
        if (pending == pending_clears_.end()) {
            return;
        }
        const auto color = pending->second;
        pending_clears_.erase(pending);
        if (!SDL_SetRenderTarget(renderer_, texture) ||
            !SDL_SetRenderDrawColorFloat(renderer_, color[0], color[1],
                                         color[2], color[3]) ||
            !SDL_RenderClear(renderer_)) {
            fail("SDL GX2 clear");
        }
    }

    void sync_gpu_target(const Surface& value, SDL_Texture* texture) {
        const auto found = gpu_targets_.find(target_key(value));
        if (found == gpu_targets_.end()) {
            return;
        }
        const auto pixels = gpu_->download(found->second);
        if (!SDL_UpdateTexture(texture, nullptr, pixels.data(),
                               static_cast<int>(value.width * 4))) {
            fail("SDL GPU target download");
        }
        gpu_->release(found->second);
        surface_cache_.erase(found->first);
        gpu_targets_.erase(found);
    }

    // Stream-out (transform feedback): a draw with GX2SetStreamOutEnable on
    // and a vertex shader with MEM_STREAM writes runs that shader as a compute
    // kernel over the draw's vertices and writes the records to the stream-out
    // buffers in guest memory (gx2_stream_out.h plans base/offset/size), where
    // the later draws of the frame fetch them as vertex data (Cemu copies them
    // into its GPU-side buffer cache instead). Synchronous: one fence wait per
    // stream-out draw. NWIIU_STREAM_OUT=0 turns it off (old behaviour: the
    // writes are dropped). Indexed and instanced stream-out draws, and vertex
    // shaders that sample textures, are not handled (logged once).
    struct StreamOutKernel {
        LatteStreamOutProgram program;
        std::vector<LatteVertexInput> inputs;
        std::string error;
        std::string spirv_error;  // eatcrash: SO_SPIRV_LAZY late compile failed (kept: no retry per job)
        uint64_t key{};
        socpu::Program cpu;  // socpu NWIIU_SO_CPU: accepted when cpu.ok()
        mutable socpu::SpecCache spec;  // yarn2 NWIIU_SO_SPEC variants of cpu
    };
    static uint64_t so_fnv(const void* data, size_t bytes, uint64_t h) {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < bytes; ++i) { h ^= p[i]; h *= 0x100000001b3ull; }
        return h;
    }
    void note_stream_out(const char* what, const Gx2State& state) {
        if (so_notes_.insert(what).second) {
            std::fprintf(stderr, "STREAM-OUT %s vs=%08X mode=%u count=%u indexed=%u inst=%u\n",
                         what, state.vertex_shader_address, state.last_draw.mode,
                         state.last_draw.count, state.last_draw.indexed ? 1u : 0u,
                         state.last_draw.instances);
        }
    }
    static bool so_trace_ranged() {
        const char* v = NWII_CACHED_GETENV("NWIIU_STREAM_OUT_TRACE");
        return v != nullptr && std::strchr(v, '-') != nullptr;
    }
    static bool so_trace_window(uint64_t swap) {
        static const std::pair<uint64_t, uint64_t> range = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_STREAM_OUT_TRACE");
            if (v == nullptr || std::strchr(v, '-') == nullptr) return std::pair<uint64_t, uint64_t>{1, 0};
            return std::pair<uint64_t, uint64_t>{std::strtoull(v, nullptr, 10),
                                                 std::strtoull(std::strchr(v, '-') + 1, nullptr, 10)};
        }();
        return swap >= range.first && swap <= range.second;
    }
    // Returns true when the stream-out ran or was queued. hoisting (yoshidraw
    // NWIIU_SO_HOIST): return false instead of flushing when its inputs read a
    // pending record, so the look-ahead stops there.
    bool run_stream_out(const Gx2State& state, bool hoisting = false) {
        rd32census::Scope rd32_scope(rd32census::kStreamOut);  // nxsnapspan census tag
        static const bool on = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_STREAM_OUT");
            return v == nullptr || v[0] != '0';
        }();
        const auto& so = state.stream_out;
        // yoshiroll2: NWIIU_STREAM_OUT_TRACE=<lo>-<hi> traces every stream-out draw of those
        // swaps (skips included) with its inputs and checksums; =1 keeps the first-32 trace.
        const bool swap_trace = so.draw_mask != 0 && so_trace_window(swap_count_);
        const auto skip = [&](const char* why) {
            if (swap_trace)
                std::fprintf(stderr, "STREAM-OUT-T swap=%llu d=%llu vs=%08X skip=%s\n",
                             static_cast<unsigned long long>(swap_count_),
                             static_cast<unsigned long long>(state.draw_count),
                             state.vertex_shader_address, why);
        };
        const uint64_t so_t0 = so_cpu_mode_ != 0 ? cpprof::now_ns() : 0;  // socpu: whole-job cost
        if (current_live_ != nullptr && current_live_->so_inline && so.draw_mask != 0) {
            // yarn2 NWIIU_SO_INLINE: the guest thread wrote the records at the
            // draw call; here, in program order, only the caches learn of it.
            if (hoisting) return false;
            for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
                if ((so.draw_mask & (1u << b)) == 0 || so.draw_bytes[b] == 0) continue;
                stream_cache_.invalidate_range(so.draw_address[b], so.draw_address[b] + so.draw_bytes[b]);
            }
            cpprof::count(cpprof::SoDraws);
            ++so_draws_;
            ++so_yarn_.inline_seen;
            return true;
        }
        if (!on || so.draw_mask == 0 || !gpu_ || state.fetch_shader_address == 0) {
            skip("off-or-no-fetch-shader");
            return false;
        }
        if (state.last_draw.indexed) { skip("indexed"); note_stream_out("indexed-draw-unsupported", state); return false; }
        if (state.last_draw.instances > 1) { skip("instanced"); note_stream_out("instanced-draw-unsupported", state); return false; }
        const uint32_t vertices = so.draw_vertices;
        if (vertices == 0) { skip("no-room-or-vertices"); return false; }
        // yarn2 NWIIU_SO_FAST: the kernel key from a per-(vs, fs) memo (cheap
        // fingerprint per draw, full key once per swap, GX2Invalidate shader
        // mode drops it: the trust of NWIIU_SHADER_MEMO); =2 checks it.
        const uint64_t ph_key0 = so_fast_mode_ != 0 ? cpprof::now_ns() : 0;
        std::optional<OwnedShaderInput> owned_in;
        uint64_t key = 0;
        const bool key_hit = so_fast_mode_ != 0 && so_fast_key(state, key);
        if (!key_hit || so_fast_mode_ == 2) {
            owned_in.emplace(read_shader_input(state));
            const auto& owned = *owned_in;
            uint64_t full = so_fnv(owned.vs.data(), owned.vs.size(), 0xcbf29ce484222325ull);
            full = so_fnv(owned.fs.data(), owned.fs.size(), full);
            full = so_fnv(owned.vs_regs.data(), owned.vs_regs.size() * 4, full);
            if (key_hit && full != key) ++so_yarn_.key_mismatch;
            key = full;
            if (so_fast_mode_ != 0 && !key_hit) so_fast_note(state, key);
        }
        if (so_fast_mode_ != 0) {
            ++(key_hit ? so_yarn_.key_hits : so_yarn_.key_misses);
            so_yarn_.ph_key_ns += cpprof::now_ns() - ph_key0;
        }
        auto it = so_kernels_.find(key);
        if (it == so_kernels_.end()) {
            if (!owned_in) owned_in.emplace(read_shader_input(state));
            const auto& owned = *owned_in;
            StreamOutKernel k;
            k.key = key;
            try {
                k.inputs = latte_vertex_inputs(owned.fs, owned.vs_regs);
                k.program = translate_streamout_compute(owned.vs, owned.vs_regs, k.inputs, so_spirv_mode_ != 1);
                for (const auto& in : k.inputs) {
                    if (!drawprep::supported_format(in.data_format)) {
                        throw std::runtime_error("unsupported vertex format " +
                                                 std::to_string(in.data_format));
                    }
                }
            } catch (const std::exception& e) {
                k.error = e.what();
                std::fprintf(stderr, "STREAM-OUT translate vs=%08X failed: %s\n",
                             state.vertex_shader_address, e.what());
            }
            // yoshiroll2 diagnostic: NWIIU_STREAM_OUT_DUMP=<dir> writes each translated kernel once
            if (const char* dir = NWII_CACHED_GETENV("NWIIU_STREAM_OUT_DUMP"); dir != nullptr && k.error.empty()) {
                try {
                    std::filesystem::create_directories(dir);
                    char name[64];
                    std::snprintf(name, sizeof(name), "so_%08X_%016llx.comp", state.vertex_shader_address,
                                  static_cast<unsigned long long>(key));
                    std::ofstream(std::filesystem::path(dir) / name) << k.program.glsl;
                } catch (const std::exception&) {
                }
            }
            // socpu NWIIU_SO_CPU: the same kernel text as a CPU program; any
            // unmatched line keeps this kernel on the GPU path (logged once).
            if (so_cpu_mode_ != 0 && k.error.empty()) {
                k.cpu = socpu::compile(k.program.glsl);
                if (k.cpu.ok()) {
                    ++so_cpu_stats_.kernels_ok;
                } else {
                    ++so_cpu_stats_.kernels_rejected;
                    std::fprintf(stderr, "SO-CPU reject vs=%08X key=%016llx: %s\n", state.vertex_shader_address,
                                 static_cast<unsigned long long>(key), k.cpu.error.c_str());
                }
            }
            // lock60c NWIIU_SO_SPIRV_LAZY: a kernel the CPU runs keeps only its text; others get their
            // SPIR-V now (disk or compile), verify compares the in-line compile with the stored copy.
            // eatcrash: a failed late compile is the kernel's error, as the in-line compile's was (kernel skipped).
            if (so_spirv_mode_ == 1 && k.error.empty() && !(so_cpu_mode_ == 1 && k.cpu.ok()) && !so_spirv_ensure(k))
                k.error = k.spirv_error;
            else if (so_spirv_mode_ == 2 && k.error.empty())
                sospirv::verify(k.program.glsl, k.program.spirv, so_spirv_dir(), so_spirv_stats_);
            if (so_spirv_mode_ == 1 && k.program.spirv.empty()) ++so_spirv_stats_.lazy_skipped;
            it = so_kernels_.emplace(key, std::move(k)).first;
        }
        const StreamOutKernel& k = it->second;
        if (!k.error.empty()) { skip("kernel-error"); return false; }
        // socpu: CPU kernels land synchronously in program order, so they are
        // never hoisted ahead of their draw and never chained on the GPU.
        const bool cpu_kernel = so_cpu_mode_ != 0 && k.cpu.ok();
        if (cpu_kernel && hoisting) return false;
        if (so_cpu_mode_ != 0 && !cpu_kernel) ++so_cpu_stats_.gpu_jobs;
        // Inputs: per vertex one vec4 per vertex input, decoded like the draw path.
        const uint32_t slots = static_cast<uint32_t>(k.inputs.size());
        const uint32_t first = state.last_draw.offset;
        // yoshidraw2 NWIIU_SO_GPU chain: inputs read from pending records of
        // this (GPU-resident) batch are gathered on the GPU (per slot).
        std::vector<sobatch::Gather> chain;
        if (!so_batch_.empty()) {
            // yoshidraw: only the buffers and blocks this kernel really reads
            // (stale attribute bindings of the yarn draws point at the records).
            bool dep = false;
            for (const auto& in : k.inputs) {
                if (in.buffer >= state.attribute_buffers.size()) continue;
                const auto& ab = state.attribute_buffers[in.buffer];
                dep = dep || (ab.valid && so_batch_.overlaps(ab.address, ab.size));
            }
            const auto block_dep = [&](uint32_t block) {
                if (block >= state.vertex_uniform_blocks.size()) return false;
                const auto& ub = state.vertex_uniform_blocks[block];
                return ub.valid && so_batch_.overlaps(ub.address, ub.size);
            };
            const bool dep_attr = dep;
            bool dep_block = false;
            for (const auto& ref : k.program.uniform_blocks) dep_block = dep_block || block_dep(ref.block);
            for (const uint32_t fb : k.program.fetch_blocks) dep_block = dep_block || block_dep(fb);
            dep = dep || dep_block;
            if (dep && !hoisting && !dep_block && !cpu_kernel && so_batch_gpu_ && so_gpu_active() &&
                !so_batch_.full_for(size_t{vertices} * std::max<uint32_t>(1u, slots) * 16u,
                                    so_out_dwords(so, vertices))) {
                dep = !so_chain_plan(state, k, first, vertices, slots, chain);
                if (dep) chain.clear();
                else ++so_stats_.chained_jobs;
            }
            if (dep) {
                if (hoisting) return false;
                ++so_stats_.read_sites[0];
                ++so_stats_.read_sites[dep_attr ? 6 : 7];
                so_flush(sobatch::Read);
            }
        }
        if (cpu_kernel && !so_batch_.empty()) {
            // a pending (GPU) job writing this job's targets must land first
            bool hit = false;
            for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b)
                if ((so.draw_mask & (1u << b)) != 0 && so.draw_bytes[b] != 0)
                    hit = hit || so_batch_.overlaps(so.draw_address[b], so.draw_bytes[b]);
            if (hit) {
                ++so_stats_.read_sites[0];
                so_flush(sobatch::Read);
            }
        }
        // yarn2 NWIIU_SO_FAST=1: referenced uniform words only, live input
        // slots only (one bulk copy per attribute buffer), straight to planes.
        std::vector<uint32_t> out;
        bool cpu_landed = false;
        if (cpu_kernel && so_cpu_mode_ == 1 && so_fast_mode_ != 0) {
            std::array<uint32_t, 12> fparams{vertices, slots, first, 0};
            uint32_t fout_dwords = 0;
            for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
                if ((so.draw_mask & (1u << b)) == 0) continue;
                fparams[4 + b] = fout_dwords;
                fparams[8 + b] = so.draw_stride[b] / 4u;
                fout_dwords += vertices * (so.draw_stride[b] / 4u);
            }
            const int r = so_cpu_fast(k, state, slots, first, vertices, fparams, fout_dwords, out);
            if (r < 0) { skip("uniforms-failed"); note_stream_out("uniforms-failed", state); return false; }
            if (r > 0 && so_fast_mode_ == 1) {
                cpu_landed = true;
                const uint64_t ph_land0 = cpprof::now_ns();
                for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
                    if ((so.draw_mask & (1u << b)) == 0 || so.draw_bytes[b] == 0) continue;
                    const auto* bytes = reinterpret_cast<const uint8_t*>(out.data() + fparams[4 + b]);
                    image_.memory.write_bytes(so.draw_address[b], std::span<const uint8_t>(bytes, so.draw_bytes[b]), 0); wgen::note_write(so.draw_address[b], so.draw_bytes[b], wgen::kSrcStreamOut);
                    stream_cache_.invalidate_range(so.draw_address[b], so.draw_address[b] + so.draw_bytes[b]);
                }
                cpprof::count(cpprof::SoDraws);
                ++so_draws_;
                so_yarn_.ph_land_ns += cpprof::now_ns() - ph_land0;
                so_cpu_stats_.total_ns += cpprof::now_ns() - so_t0;
                ++so_yarn_.fast_jobs;
                feat::use(feat::so_fast_jobs);  // featlog evidence
                so_inline_compare(k, out, vertices, fparams);
                if (swap_trace)
                    std::fprintf(stderr, "STREAM-OUT-T swap=%llu d=%llu vs=%08X key=%016llx verts=%u first=%u fast out_fnv=%016llx\n",
                                 static_cast<unsigned long long>(swap_count_),
                                 static_cast<unsigned long long>(state.draw_count), state.vertex_shader_address,
                                 static_cast<unsigned long long>(key), vertices, first,
                                 static_cast<unsigned long long>(so_fnv(out.data(), out.size() * 4, 0xcbf29ce484222325ull)));
                return true;
            }
            if (r > 0) so_fast_out_ = std::move(out);  // =2: compared with the legacy result below
            out.clear();
        }
        const uint64_t ph_in0 = so_cpu_mode_ != 0 ? cpprof::now_ns() : 0;
        std::vector<uint8_t> input(size_t{vertices} * std::max<uint32_t>(1u, slots) * 16u, 0);
        {
            // nxsofast NWIIU_SO_GATHER_ONCE (default 1): one bulk copy per attribute
            // buffer instead of one per slot (byte-identical rows; =0 legacy per
            // slot, =2 build both, count diffs, the per-slot rows land).
            auto& gs = so_gather_slots_;
            gs.resize(slots);
            for (uint32_t slot = 0; slot < slots; ++slot) {
                const auto& in = k.inputs[slot];
                if (in.buffer >= state.attribute_buffers.size()) return false;
                bool chained = false;
                for (const auto& g : chain) chained = chained || g.dst_dword == slot * 4u;
                gs[slot] = drawprep::SoSlot{in.buffer,
                                            drawprep::InputFmt{in.data_format, in.offset, in.endian, in.num_format,
                                                               in.is_signed,
                                                               vtx_int_on_ && vertex_attr_is_int(true, in.num_format)},
                                            chained};
            }
            auto& gb = so_gather_bufs_;
            gb.resize(state.attribute_buffers.size());
            for (size_t b = 0; b < gb.size(); ++b) {
                const auto& src = state.attribute_buffers[b];
                gb[b] = drawprep::SoBuffer{src.address, src.stride, src.size, src.valid};
            }
            const std::span<const drawprep::SoSlot> sl(gs);
            const std::span<const drawprep::SoBuffer> sb(gb);
            const uint64_t reads0 = so_gather_scratch_.bulk_reads;
            drawprep::gather_so_input(mem_, sl, sb, first, vertices, input.data(), so_gather_scratch_,
                                      so_gather_mode_ == 1);
            ++so_yarn_.gather_jobs;
            feat::use(feat::so_gather_jobs);  // featlog evidence
            so_yarn_.gather_reads += so_gather_scratch_.bulk_reads - reads0;
            if (so_gather_mode_ == 2) {
                std::vector<uint8_t> once(input.size(), 0);
                const uint64_t reads1 = so_gather_scratch_.bulk_reads;
                drawprep::gather_so_input(mem_, sl, sb, first, vertices, once.data(), so_gather_scratch_, true);
                so_yarn_.gather_reads += so_gather_scratch_.bulk_reads - reads1;
                if (once != input) ++so_yarn_.gather_diff;
            }
        }
        if (so_cpu_mode_ != 0) so_yarn_.ph_in_ns += cpprof::now_ns() - ph_in0;
        const uint64_t ph_uni0 = so_cpu_mode_ != 0 ? cpprof::now_ns() : 0;
        std::vector<uint32_t> uniforms;
        try {
            uniforms = gpu_uniforms(state.uniforms.vertex(), state.vertex_uniform_blocks,
                                    k.program.uniform_blocks, k.program.fetch_blocks);
        } catch (const std::exception& e) {
            skip("uniforms-failed");
            note_stream_out("uniforms-failed", state);
            return false;
        }
        if (so_cpu_mode_ != 0) so_yarn_.ph_uni_ns += cpprof::now_ns() - ph_uni0;
        std::array<uint32_t, 12> params{vertices, slots, first, 0};
        uint32_t out_dwords = 0;
        for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
            if ((so.draw_mask & (1u << b)) == 0) continue;
            params[4 + b] = out_dwords;
            params[8 + b] = so.draw_stride[b] / 4u;
            out_dwords += vertices * (so.draw_stride[b] / 4u);
        }
        if (cpu_kernel && so_cpu_mode_ == 1)
            cpu_landed = so_cpu_exec(k, state, input, slots, uniforms, params, vertices, first, out_dwords, out);
        if (cpu_landed && so_fast_mode_ == 2) so_fast_compare(k, out, vertices, params);
        if (cpu_landed) so_inline_compare(k, out, vertices, params);
        // lock60c: GPU fallback. eatcrash: no SPIR-V (NX pack miss) = skip this job (the CPU path keeps the others);
        // before, the compile's throw escaped the render thread (std::terminate).
        if (!cpu_landed && k.program.spirv.empty() && !so_spirv_ensure(it->second)) {
            skip("spirv-missing");
            note_stream_out("spirv-missing", state);
            return false;
        }
        if (!cpu_landed && so_batching() && !(cpu_kernel && so_cpu_mode_ == 2)) {
            // yoshidraw NWIIU_SO_BATCH: queue; the results are written when a
            // reader, a non-draw command or render-thread idle needs them.
            if (so_batch_.full_for(input.size(), out_dwords)) so_flush(sobatch::Cap);
            const uint32_t base = so_batch_.reserve_out(out_dwords);
            sobatch::Job job;
            job.key = k.key;
            job.spirv = &k.program.spirv;
            job.uniforms = std::move(uniforms);
            job.params = params;
            job.input = std::move(input);
            job.vertices = vertices;
            job.vs = state.vertex_shader_address;
            job.ticket = current_ticket_;
            if (so_audit_) job.uni_fnv = so_fnv(job.uniforms.data(), job.uniforms.size() * 4, 0xcbf29ce484222325ull);
            uint32_t rebased = 0;
            for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
                if ((so.draw_mask & (1u << b)) == 0) continue;
                job.params[4 + b] += base;
                rebased |= 1u << b;
                if (so.draw_bytes[b] == 0) continue;
                job.writes[job.write_count++] = {so.draw_address[b], so.draw_bytes[b], job.params[4 + b],
                                                 vertices * (so.draw_stride[b] / 4u) * 4u};
            }
            if (so_batch_.empty()) {
                so_batch_gpu_ = so_gpu_active();
                so_pending_min_.store(std::max<uint64_t>(1, current_ticket_), std::memory_order_seq_cst);  // sogpu
            }
            so_batch_.add(std::move(job));
            if (so_batch_gpu_) {
                // yoshidraw2 NWIIU_SO_GPU: the GPU side owns inputs and uniforms now
                auto& j = so_batch_.jobs().back();
                gpu_->so_gpu_add(j.key, j.spirv, std::move(j.uniforms), j.params, rebased,
                                 std::move(j.input), j.vertices, base, out_dwords, std::move(chain));
            }
            return true;
        }
        if (!cpu_landed) {
            const uint64_t rt0 = cpprof::now_ns();
            try {
                cpprof::EventScope cp_so(cpprof::EvSo);
                cpprof::count(cpprof::SoWaits);
                out = gpu_->run_stream_out(k.key, k.program.spirv, uniforms,
                                           std::span<const uint32_t, 12>(params), input,
                                           vertices, out_dwords);
            } catch (const std::exception& e) {
                std::fprintf(stderr, "STREAM-OUT run vs=%08X failed: %s\n",
                             state.vertex_shader_address, e.what());
                so_kernels_[key].error = e.what();
                skip("run-failed");
                return false;
            }
            so_spike_ns_ += cpprof::now_ns() - rt0;
            if (cpu_kernel && so_cpu_mode_ == 2)
                so_cpu_verify(k, state, input, slots, uniforms, params, vertices, first, out_dwords, out);
        }
        cpprof::count(cpprof::SoDraws);
        const uint64_t ph_land0 = cpu_landed ? cpprof::now_ns() : 0;
        for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
            if ((so.draw_mask & (1u << b)) == 0 || so.draw_bytes[b] == 0) continue;
            const auto* bytes = reinterpret_cast<const uint8_t*>(out.data() + params[4 + b]);
            image_.memory.write_bytes(so.draw_address[b],
                                      std::span<const uint8_t>(bytes, so.draw_bytes[b]), 0);
            stream_cache_.invalidate_range(so.draw_address[b],
                                           so.draw_address[b] + so.draw_bytes[b]);
            if (so_audit_) so_audit_land(state.vertex_shader_address, current_ticket_, so_fnv(uniforms.data(), uniforms.size() * 4, 0xcbf29ce484222325ull),
                                         so.draw_address[b], bytes, so.draw_bytes[b]);
        }
        ++so_draws_;
        if (cpu_landed) so_yarn_.ph_land_ns += cpprof::now_ns() - ph_land0;
        if (cpu_landed) so_cpu_stats_.total_ns += cpprof::now_ns() - so_t0;
        if (swap_trace) {
            std::string t;
            char part[192];
            std::snprintf(part, sizeof(part),
                          "STREAM-OUT-T swap=%llu d=%llu vs=%08X key=%016llx verts=%u first=%u mode=%u",
                          static_cast<unsigned long long>(swap_count_),
                          static_cast<unsigned long long>(state.draw_count),
                          state.vertex_shader_address, static_cast<unsigned long long>(key),
                          vertices, first, state.last_draw.mode);
            t += part;
            for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
                if ((so.draw_mask & (1u << b)) == 0) continue;
                std::snprintf(part, sizeof(part), " so%u=%08X+%u(base=%08X size=%u off=%u stride=%u)", b,
                              so.draw_address[b], so.draw_bytes[b], so.base[b], so.size[b],
                              so.offset[b], so.draw_stride[b]);
                t += part;
            }
            for (uint32_t slot = 0; slot < slots; ++slot) {
                const auto& in = k.inputs[slot];
                const bool okb = in.buffer < state.attribute_buffers.size();
                const auto* src = okb ? &state.attribute_buffers[in.buffer] : nullptr;
                std::snprintf(part, sizeof(part), " in%u=b%u@%08X/%u/s%u+%u f%X e%u v%u", slot, in.buffer,
                              src ? src->address : 0u, src ? src->size : 0u, src ? src->stride : 0u,
                              in.offset, in.data_format, in.endian, src && src->valid ? 1u : 0u);
                t += part;
            }
            std::snprintf(part, sizeof(part), " in_fnv=%016llx uni_fnv=%016llx uni_words=%zu out_fnv=%016llx out=",
                          static_cast<unsigned long long>(so_fnv(input.data(), input.size(), 0xcbf29ce484222325ull)),
                          static_cast<unsigned long long>(so_fnv(uniforms.data(), uniforms.size() * 4, 0xcbf29ce484222325ull)),
                          uniforms.size(),
                          static_cast<unsigned long long>(so_fnv(out.data(), out.size() * 4, 0xcbf29ce484222325ull)));
            t += part;
            for (uint32_t i = 0; i < 6 && i < out.size(); ++i) {
                std::snprintf(part, sizeof(part), "%s%08X", i ? "," : "", out[i]);
                t += part;
            }
            // the referenced uniform vectors (they follow the register words) + block addresses
            const size_t refs = k.program.uniform_blocks.size();
            t += " ub=";
            for (size_t r = 0; r < refs; ++r) {
                const auto& ref = k.program.uniform_blocks[r];
                const bool vb = ref.block < state.vertex_uniform_blocks.size() &&
                                state.vertex_uniform_blocks[ref.block].valid;
                std::snprintf(part, sizeof(part), "%s%u.%u@%08X", r ? "," : "", ref.block, ref.vector,
                              vb ? state.vertex_uniform_blocks[ref.block].address : 0u);
                t += part;
            }
            t += " vec=";
            const size_t first_ref = uniforms.size() >= refs * 4 ? uniforms.size() - refs * 4 : 0;
            for (size_t w = first_ref; w < uniforms.size() && w < first_ref + 16; ++w) {
                float f;
                std::memcpy(&f, &uniforms[w], 4);
                std::snprintf(part, sizeof(part), "%s%.4g", w != first_ref ? "," : "", f);
                t += part;
            }
            std::fprintf(stderr, "%s fb=%zu\n", t.c_str(), k.program.fetch_blocks.size());
        }
        if (NWII_CACHED_GETENV("NWIIU_STREAM_OUT_TRACE") != nullptr && !so_trace_ranged() && so_traced_ < 32) {
            ++so_traced_;
            std::fprintf(stderr, "STREAM-OUT draw#%llu vs=%08X verts=%u mask=%X buf0=%08X+%u",
                         static_cast<unsigned long long>(state.draw_count),
                         state.vertex_shader_address, vertices, so.draw_mask,
                         so.draw_address[0], so.draw_bytes[0]);
            for (uint32_t i = 0; i < 6 && i < out.size(); ++i)
                std::fprintf(stderr, " %08X", out[i]);
            std::fputc('\n', stderr);
        }
        return true;
    }

    // socpu NWIIU_SO_CPU (so_cpu.h): run an accepted kernel on the CPU into
    // `out` (same layout as the GPU path's soOut). A record word the kernel
    // does not write keeps the target's current bytes (hardware component
    // mask; the GPU path leaves stale buffer words there). False = the job
    // does not fit the program (counted, the caller takes the GPU path).
    bool so_cpu_exec(const StreamOutKernel& k, const Gx2State& state, const std::vector<uint8_t>& input,
                     uint32_t slots, const std::vector<uint32_t>& uniforms, const std::array<uint32_t, 12>& params,
                     uint32_t vertices, uint32_t first, uint32_t out_dwords, std::vector<uint32_t>& out) {
        socpu::Job job;
        job.input = reinterpret_cast<const uint32_t*>(input.data());
        job.slots = slots;
        job.uniforms = uniforms.data();
        job.uniform_words = uniforms.size();
        job.vertices = vertices;
        job.first = first;
        const socpu::Program* p = so_spec_mode_ == 1 ? so_spec_pick(k, job) : &k.cpu;
        if (!so_cpu_land(*p, k, state, job, params, vertices, out_dwords, out)) return false;
        if (so_spec_mode_ == 2) so_spec_verify(k, state, job, params, vertices, out_dwords, out);
        return true;
    }
    // Runs program p (k.cpu or a variant of it) for job into out; false = refused.
    bool so_cpu_land(const socpu::Program& p, const StreamOutKernel& k, const Gx2State& state, socpu::Job job,
                     const std::array<uint32_t, 12>& params, uint32_t vertices, uint32_t out_dwords,
                     std::vector<uint32_t>& out) {
        cpprof::EventScope cp_so(cpprof::EvSo);
        const uint64_t t0 = cpprof::now_ns();
        const auto& so = state.stream_out;
        out.assign(out_dwords, 0);
        for (uint32_t b = 0; b < 4; ++b) {
            job.base[b] = params[4 + b];
            job.stride[b] = params[8 + b];
        }
        job.out = out.data();
        job.out_words = out.size();
        std::string why;
        if (!socpu::run(p, job, &why)) {
            ++so_cpu_stats_.refused_jobs;
            if (so_notes_.insert("socpu-refused-" + why).second)
                std::fprintf(stderr, "SO-CPU refused vs=%08X key=%016llx: %s (GPU path)\n",
                             state.vertex_shader_address, static_cast<unsigned long long>(k.key), why.c_str());
            out.clear();
            return false;
        }
        for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
            if ((so.draw_mask & (1u << b)) == 0 || so.draw_bytes[b] == 0) continue;
            if (socpu::covers(p, b, params[8 + b])) continue;
            // keep the words the kernel does not export: copy the target in, then overlay
            std::vector<uint32_t> keep(out.begin() + params[4 + b],
                                       out.begin() + params[4 + b] + so.draw_bytes[b] / 4u);
            image_.memory.read_bytes(so.draw_address[b],
                                     std::span<uint8_t>(reinterpret_cast<uint8_t*>(out.data() + params[4 + b]),
                                                        so.draw_bytes[b]), 0);
            for (const auto& st : p.stores) {
                if (st.buffer != b) continue;
                for (uint32_t v = 0; v < vertices; ++v) {
                    const size_t w = size_t{v} * params[8 + b] + st.offset;
                    if (w < keep.size()) out[params[4 + b] + w] = keep[w];
                }
            }
            ++so_cpu_stats_.partial_jobs;
        }
        ++so_cpu_stats_.jobs;
        so_cpu_stats_.vertices += vertices;
        so_cpu_stats_.ns += cpprof::now_ns() - t0;
        so_spike_ns_ += cpprof::now_ns() - t0;
        return true;
    }

    // ---- yarn2 NWIIU_SO_SPEC / NWIIU_SO_FAST (so_cpu.h) ------------------------
    // The variant of k.cpu for this job's scalar classes (generic past the cache cap).
    const socpu::Program* so_spec_pick(const StreamOutKernel& k, const socpu::Job& job) {
        if (k.cpu.spec_slots.empty()) return &k.cpu;
        if (!socpu::eval_scalars(k.cpu, job.uniforms, job.uniform_words, so_scalars_)) return &k.cpu;
        bool built = false;
        const socpu::Program* p = k.spec.get(k.cpu, socpu::spec_key(k.cpu, so_scalars_.data()), &built);
        ++so_yarn_.spec_jobs;
        feat::use(feat::so_spec_jobs);  // featlog evidence
        so_yarn_.spec_built += built ? 1 : 0;
        so_yarn_.spec_generic += p == &k.cpu ? 1 : 0;
        so_yarn_.ops_generic += k.cpu.code.size();
        so_yarn_.ops_run += p->code.size();
        so_yarn_.slots_generic += static_cast<uint64_t>(std::popcount(k.cpu.live_slots));
        so_yarn_.slots_run += static_cast<uint64_t>(std::popcount(p->live_slots));
        return p;
    }
    // NWIIU_SO_SPEC=2: the generic result landed in out; run the variant and compare.
    void so_spec_verify(const StreamOutKernel& k, const Gx2State& state, const socpu::Job& job,
                        const std::array<uint32_t, 12>& params, uint32_t vertices, uint32_t out_dwords,
                        const std::vector<uint32_t>& out) {
        const socpu::Program* p = so_spec_pick(k, job);
        if (p == &k.cpu) return;
        std::vector<uint32_t> alt;
        if (!so_cpu_land(*p, k, state, job, params, vertices, out_dwords, alt)) {
            ++so_yarn_.verify_refused;
            return;
        }
        // undo the double count of the second run
        --so_cpu_stats_.jobs;
        so_cpu_stats_.vertices -= vertices;
        for (const auto& st : k.cpu.stores) {
            for (uint32_t v = 0; v < vertices; ++v) {
                const size_t w = params[4 + st.buffer] + size_t{v} * params[8 + st.buffer] + st.offset;
                if (w >= out.size() || w >= alt.size()) break;
                ++so_yarn_.verify_words;
                if (out[w] != alt[w]) {
                    feat::use(feat::so_spec_diff);  // featlog
                    if (so_yarn_.verify_diff++ == 0)
                        std::fprintf(stderr, "SO-SPEC differ key=%016llx v%u b%u+%u generic=%08X variant=%08X\n",
                                     static_cast<unsigned long long>(k.key), v, st.buffer, st.offset, out[w], alt[w]);
                }
            }
        }
    }
    // SO_FAST=2: the fast result (so_fast_out_) against the legacy CPU result that landed.
    void so_fast_compare(const StreamOutKernel& k, const std::vector<uint32_t>& out, uint32_t vertices,
                         const std::array<uint32_t, 12>& params) {
        if (so_fast_out_.empty()) return;
        for (const auto& st : k.cpu.stores) {
            for (uint32_t v = 0; v < vertices; ++v) {
                const size_t w = params[4 + st.buffer] + size_t{v} * params[8 + st.buffer] + st.offset;
                if (w >= out.size() || w >= so_fast_out_.size()) break;
                ++so_yarn_.fast_words;
                if (out[w] != so_fast_out_[w]) feat::use(feat::so_fast_diff);  // featlog
                if (out[w] != so_fast_out_[w] && so_yarn_.fast_diff++ == 0)
                    std::fprintf(stderr, "SO-FAST differ key=%016llx v%u b%u+%u legacy=%08X fast=%08X\n",
                                 static_cast<unsigned long long>(k.key), v, st.buffer, st.offset, out[w],
                                 so_fast_out_[w]);
            }
        }
        so_fast_out_.clear();
    }
    // NWIIU_SO_INLINE=2: the records the guest thread computed for this queued
    // draw (after draining the queue, so it saw every earlier landing) against
    // the render thread's CPU result that landed.
    void so_inline_compare(const StreamOutKernel& k, const std::vector<uint32_t>& out, uint32_t vertices,
                           const std::array<uint32_t, 12>& params) {
        if (current_live_ == nullptr || !current_live_->so_check) return;
        const auto& g = *current_live_->so_check;
        ++so_yarn_.inline_checked;
        for (const auto& st : k.cpu.stores) {
            for (uint32_t v = 0; v < vertices; ++v) {
                const size_t w = params[4 + st.buffer] + size_t{v} * params[8 + st.buffer] + st.offset;
                if (w >= out.size()) break;
                ++so_yarn_.inline_words;
                if (w >= g.size() || out[w] != g[w]) {
                    if (so_yarn_.inline_diff++ == 0)
                        std::fprintf(stderr, "SO-INLINE differ key=%016llx v%u b%u+%u render=%08X guest=%08X\n",
                                     static_cast<unsigned long long>(k.key), v, st.buffer, st.offset, out[w],
                                     w < g.size() ? g[w] : 0u);
                }
            }
        }
    }
    // Kernel-key memo per (vs, fs) descriptor: fingerprint equal, same swap
    // window (NWIIU_SHADER_MEMO_RECHECK, default 1), no GX2Invalidate shader
    // mode since it was stored.
    bool so_fast_key(const Gx2State& state, uint64_t& key) {
        drawprep::drain_invalidates(
            so_fast_seen_inv_, state.invalidate_seq, state.invalidate_ring,
            [&](uint32_t mode, uint32_t, uint32_t) { if ((mode & 0x8u) != 0) so_fast_memo_.clear(); },
            [&](uint32_t) { so_fast_memo_.clear(); },
            [&](uint32_t mode) { if ((mode & 0x8u) != 0) so_fast_memo_.clear(); });
        static const size_t recheck = envparse::count_at_least(std::getenv("NWIIU_SHADER_MEMO_RECHECK"), 1, 1);
        const auto it = so_fast_memo_.find({state.vertex_shader_address, state.fetch_shader_address});
        if (it == so_fast_memo_.end() || swap_count_ < it->second.swap || swap_count_ - it->second.swap >= recheck)
            return false;
        if (drawprep::shader_fingerprint(mem_, state.vertex_shader_address, drawprep::vs_layout) != it->second.fp_vs ||
            drawprep::shader_fingerprint(mem_, state.fetch_shader_address, drawprep::fs_layout) != it->second.fp_fs)
            return false;
        key = it->second.key;
        return true;
    }
    void so_fast_note(const Gx2State& state, uint64_t key) {
        auto& e = so_fast_memo_[{state.vertex_shader_address, state.fetch_shader_address}];
        e.fp_vs = drawprep::shader_fingerprint(mem_, state.vertex_shader_address, drawprep::vs_layout);
        e.fp_fs = drawprep::shader_fingerprint(mem_, state.fetch_shader_address, drawprep::fs_layout);
        e.swap = swap_count_;
        e.key = key;
    }
    // yarn2: one uniform image word range read the way gpu_uniforms reads it
    // (captured copy when the render thread has one, else big-endian words).
    template <class Mem>
    static void so_upload(const Mem& mem, uint32_t address, std::span<uint32_t> words) {
        if constexpr (std::endian::native == std::endian::little &&
                      requires { mem.captured_span(address, uint32_t{}); }) {
            if (const auto* bytes = mem.captured_span(address, static_cast<uint32_t>(words.size_bytes()))) {
                std::memcpy(words.data(), bytes, words.size_bytes());
                return;
            }
        }
        for (size_t i = 0; i < words.size(); ++i) words[i] = SDL_Swap32(mem.read32(address + uint32_t(i * 4), 0));
    }
    // The words of the gpu_uniforms image the program reads (others stay 0);
    // returns the image size the legacy path would build (run() refuses a
    // program needing more, exactly as before). Throws like gpu_uniforms.
    template <class Mem>
    static size_t so_fill_uniforms(const Mem& mem, const Gx2State& state, const LatteStreamOutProgram& program,
                                   const socpu::Program& cpu, std::vector<uint32_t>& uni) {
        const auto& refs = program.uniform_blocks;
        const auto& fbs = program.fetch_blocks;
        const uint32_t fv = latte_fetch_block_vectors(fbs.size());
        const size_t ref_words = refs.empty() ? 4u : refs.size() * 4u;
        const size_t image_words = 1024u + ref_words + fbs.size() * size_t{fv} * 4u;
        uni.assign(std::max<uint32_t>(1u, cpu.uniform_words), 0u);
        const auto upload = [&mem](uint32_t address, std::span<uint32_t> words) { so_upload(mem, address, words); };
        const auto& regs = state.uniforms.vertex();
        int64_t loaded_ref = -1;
        std::array<uint32_t, 4> vec{};
        for (const auto& u : cpu.uniform_loads) {
            const uint32_t w = u.word;
            if (w >= image_words) continue;  // run() refuses (uniform words) before reading
            uint32_t value = 0;
            if (w < 1024u) {
                value = regs[w];
            } else if (w < 1024u + ref_words) {
                const uint32_t r = (w - 1024u) / 4u;
                if (!refs.empty()) {
                    if (loaded_ref != r) {
                        vec = load_uniform_vector(state.vertex_uniform_blocks, refs[r], upload);
                        loaded_ref = r;
                    }
                    value = vec[(w - 1024u) % 4u];
                }
            } else {
                const size_t f = w - 1024u - ref_words;
                const size_t j = f / (size_t{fv} * 4u), o = f % (size_t{fv} * 4u);
                const uint32_t block = fbs[j];
                if (block < state.vertex_uniform_blocks.size() && state.vertex_uniform_blocks[block].valid &&
                    o < std::min<size_t>(state.vertex_uniform_blocks[block].size / 4u, size_t{fv} * 4u)) {
                    uint32_t one = 0;
                    upload(state.vertex_uniform_blocks[block].address + static_cast<uint32_t>(o * 4u),
                           std::span<uint32_t>(&one, 1));
                    value = one;
                }
            }
            uni[w] = value;
        }
        return image_words;
    }
    struct SoPlanes {
        std::vector<std::vector<uint32_t>> planes;
        std::vector<const uint32_t*> ptr;
        std::vector<uint32_t> words;
        std::vector<uint8_t> bulk;
    };
    // The live input slots of p, decoded exactly like the legacy soIn rows
    // (drawprep::decode_vertices), one bulk copy per attribute buffer range,
    // into planes. False = a slot names a buffer past the table (legacy: skip).
    template <class Mem>
    bool so_fill_planes(const Mem& mem, const Gx2State& state, const std::vector<LatteVertexInput>& inputs,
                        const socpu::Program& p, uint32_t first, uint32_t vertices, SoPlanes& sp) const {
        const uint32_t slots = static_cast<uint32_t>(inputs.size());
        sp.planes.resize(slots);
        sp.ptr.assign(slots, nullptr);
        sp.words.assign(slots, 0);
        for (uint32_t slot = 0; slot < slots; ++slot)
            if (inputs[slot].buffer >= state.attribute_buffers.size()) return false;
        std::vector<bool> done(slots, false);
        for (uint32_t slot = 0; slot < slots; ++slot) {
            if (!p.slot_live(slot) || done[slot]) continue;
            const auto& in0 = inputs[slot];
            const auto& source = state.attribute_buffers[in0.buffer];
            if (!source.valid) continue;  // zero, like an unbound input
            const uint32_t available = source.stride == 0 ? 0u : source.size / source.stride;
            const uint32_t limit = source.stride == 0 ? first + vertices : std::min(first + vertices, available);
            uint64_t lo = ~uint64_t{0}, hi = 0;
            bool bulk = limit > first;
            for (uint32_t s2 = slot; s2 < slots && bulk; ++s2) {
                const auto& in = inputs[s2];
                if (!p.slot_live(s2) || in.buffer != in0.buffer) continue;
                const uint32_t eb = drawprep::element_bytes(in.data_format);
                if (eb == 0) { bulk = false; break; }
                const uint64_t a = uint64_t{source.address} + in.offset +
                                   (source.stride == 0 ? 0 : uint64_t{first} * source.stride);
                const uint64_t z = source.stride == 0
                                       ? a + eb
                                       : uint64_t{source.address} + in.offset + uint64_t{limit - 1} * source.stride + eb;
                lo = std::min(lo, a);
                hi = std::max(hi, z);
            }
            bulk = bulk && hi > lo && drawprep::bulk_read(mem, lo, hi - lo, sp.bulk);
            for (uint32_t s2 = slot; s2 < slots; ++s2) {
                const auto& in = inputs[s2];
                if (!p.slot_live(s2) || in.buffer != in0.buffer) continue;
                done[s2] = true;
                const uint32_t pitch = drawprep::stream_pitch(in.data_format);
                const drawprep::InputFmt fmt{in.data_format, in.offset, in.endian, in.num_format, in.is_signed,
                                             vtx_int_on_ && vertex_attr_is_int(true, in.num_format)};
                auto& plane = sp.planes[s2];
                plane.assign(size_t{vertices} * (pitch / 4u), 0u);
                auto* dst = reinterpret_cast<uint8_t*>(plane.data());
                if (bulk)
                    drawprep::decode_vertices_impl(drawprep::BulkView{sp.bulk.data(), static_cast<uint32_t>(lo)}, fmt,
                                                   source.address, source.stride, available, first, vertices, dst);
                else
                    drawprep::decode_vertices(mem, fmt, source.address, source.stride, available, first, vertices,
                                              dst);
                sp.ptr[s2] = plane.data();
                sp.words[s2] = std::min<uint32_t>(pitch / 4u, 4u);
            }
        }
        return true;
    }
    // One CPU job the fast way. 1 = ran (out holds the records), 0 = refused
    // (caller takes the legacy path), -1 = the uniform read failed (caller skips,
    // like the legacy path).
    int so_cpu_fast(const StreamOutKernel& k, const Gx2State& state, uint32_t slots, uint32_t first,
                    uint32_t vertices, const std::array<uint32_t, 12>& params, uint32_t out_dwords,
                    std::vector<uint32_t>& out) {
        const uint64_t ph_uni0 = cpprof::now_ns();
        size_t image_words = 0;
        try {
            image_words = so_fill_uniforms(mem_, state, k.program, k.cpu, so_uni_);
        } catch (const std::exception&) {
            return -1;
        }
        so_yarn_.ph_uni_ns += cpprof::now_ns() - ph_uni0;
        socpu::Job job;
        job.slots = slots;
        job.uniforms = so_uni_.data();
        job.uniform_words = image_words;
        job.vertices = vertices;
        job.first = first;
        const socpu::Program* p = so_spec_mode_ == 1 ? so_spec_pick(k, job) : &k.cpu;
        const uint64_t ph_in0 = cpprof::now_ns();
        if (!so_fill_planes(mem_, state, k.inputs, *p, first, vertices, so_planes_)) return 0;
        so_yarn_.ph_in_ns += cpprof::now_ns() - ph_in0;
        job.planes = so_planes_.ptr.data();
        job.plane_words = so_planes_.words.data();
        // the planes hold only the program's live slots: a variant must not read others
        if (!so_cpu_land(*p, k, state, job, params, vertices, out_dwords, out)) return 0;
        if (so_spec_mode_ == 2) so_spec_verify(k, state, job, params, vertices, out_dwords, out);
        return 1;
    }
    // NWIIU_SO_CPU=2: the GPU result landed; compare the CPU result on the
    // words the kernel writes, per kernel key (SO-CPU-VERIFY lines).
    void so_cpu_verify(const StreamOutKernel& k, const Gx2State& state, const std::vector<uint8_t>& input,
                       uint32_t slots, const std::vector<uint32_t>& uniforms, const std::array<uint32_t, 12>& params,
                       uint32_t vertices, uint32_t first, uint32_t out_dwords, const std::vector<uint32_t>& gpu_out) {
        std::vector<uint32_t> cpu_out;
        if (!so_cpu_exec(k, state, input, slots, uniforms, params, vertices, first, out_dwords, cpu_out)) return;
        auto& v = so_cpu_verify_[k.key];
        v.vs = state.vertex_shader_address;
        ++v.jobs;
        const auto& so = state.stream_out;
        for (const auto& st : k.cpu.stores) {
            const uint32_t b = st.buffer;
            if ((so.draw_mask & (1u << b)) == 0) continue;
            for (uint32_t vtx = 0; vtx < vertices; ++vtx) {
                const size_t rel = size_t{vtx} * params[8 + b] + st.offset;
                if (rel * 4u >= so.draw_bytes[b]) break;
                const size_t w = params[4 + b] + rel;
                if (w >= gpu_out.size() || w >= cpu_out.size()) break;
                ++v.words;
                if (gpu_out[w] == cpu_out[w]) continue;
                const uint32_t ulp = socpu::ulp_distance(gpu_out[w], cpu_out[w]);
                if (ulp == 0) {
                    ++v.zero_sign;  // +0 vs -0
                    continue;
                }
                ++v.diff;
                if (ulp > v.max_ulp) {
                    v.max_ulp = ulp;
                    v.first_vertex = vtx;
                    v.first_offset = st.offset | (b << 16);
                    v.gpu = gpu_out[w];
                    v.cpu = cpu_out[w];
                }
            }
        }
    }
    // lock60c NWIIU_SO_SPIRV_LAZY (runtime/so_spirv.h)
    std::string so_spirv_dir() const {
        const char* d = std::getenv("NWIIU_SHADER_CACHE_DIR");
        return d != nullptr ? std::string(d) : std::string();
    }
    // false = no SPIR-V (never throws; eatcrash): k.spirv_error says why, logged once per kernel.
    bool so_spirv_ensure(StreamOutKernel& k) {
        if (!k.program.spirv.empty()) return true;
        if (!k.error.empty()) return false;
        const bool fresh = k.spirv_error.empty();
        if (sospirv::ensure(k.program.spirv, k.spirv_error, k.program.glsl, so_spirv_dir(), latte_streamout_spirv,
                            so_spirv_stats_))
            return true;
        if (fresh)
            std::fprintf(stderr, "SO-SPIRV failed key=%016llx: %.200s (job skipped)\n",
                         static_cast<unsigned long long>(k.key), k.spirv_error.c_str());
        return false;
    }
    void so_cpu_report(unsigned long long swap) {
        if (so_spirv_mode_ != 0) {
            const auto& z = so_spirv_stats_;
            framelog::print("SO-SPIRV swap=%llu mode=%d lazy_skipped=%llu compiled=%llu disk_hits=%llu disk_stores=%llu "
                            "verified=%llu mismatches=%llu failed=%llu\n",
                            swap, so_spirv_mode_, static_cast<unsigned long long>(z.lazy_skipped),
                            static_cast<unsigned long long>(z.compiled), static_cast<unsigned long long>(z.disk_hits),
                            static_cast<unsigned long long>(z.disk_stores), static_cast<unsigned long long>(z.verified),
                            static_cast<unsigned long long>(z.mismatches), static_cast<unsigned long long>(z.failed));
        }
        auto& s = so_cpu_stats_;
        framelog::print("SO-CPU swap=%llu mode=%d jobs=%llu verts=%llu us=%.0f us_per_job=%.2f job_total_us=%.0f gpu_jobs=%llu "
                        "refused=%llu partial=%llu kernels_ok=%llu kernels_rejected=%llu\n",
                        swap, so_cpu_mode_, static_cast<unsigned long long>(s.jobs),
                        static_cast<unsigned long long>(s.vertices), s.ns / 1e3,
                        s.jobs ? s.ns / 1e3 / static_cast<double>(s.jobs) : 0.0, s.total_ns / 1e3,
                        static_cast<unsigned long long>(s.gpu_jobs), static_cast<unsigned long long>(s.refused_jobs),
                        static_cast<unsigned long long>(s.partial_jobs), static_cast<unsigned long long>(s.kernels_ok),
                        static_cast<unsigned long long>(s.kernels_rejected));
        for (const auto& [key, v] : so_cpu_verify_) {
            framelog::print("SO-CPU-VERIFY swap=%llu key=%016llx vs=%08X jobs=%llu words=%llu diff=%llu zero_sign=%llu "
                            "max_ulp=%u first=v%u/b%u+%u gpu=%08X cpu=%08X\n",
                            swap, static_cast<unsigned long long>(key), v.vs, static_cast<unsigned long long>(v.jobs),
                            static_cast<unsigned long long>(v.words), static_cast<unsigned long long>(v.diff),
                            static_cast<unsigned long long>(v.zero_sign), v.max_ulp, v.first_vertex,
                            v.first_offset >> 16, v.first_offset & 0xFFFFu, v.gpu, v.cpu);
        }
        so_cpu_verify_.clear();
        if (so_fast_mode_ != 0 || so_spec_mode_ != 0 || so_cpu_mode_ != 0 || so_gather_mode_ == 2) {
            const auto& y = so_yarn_;
            framelog::print("SO-YARN swap=%llu fast=%d spec=%d ph_key_us=%.0f ph_in_us=%.0f ph_uni_us=%.0f ph_land_us=%.0f "
                            "key_hits=%llu key_misses=%llu key_mismatch=%llu fast_jobs=%llu fast_words=%llu fast_diff=%llu "
                            "spec_jobs=%llu built=%llu generic=%llu ops=%llu/%llu slots=%llu/%llu verify_words=%llu "
                            "verify_diff=%llu verify_refused=%llu inline_seen=%llu inline_checked=%llu inline_words=%llu "
                            "inline_diff=%llu gather=%d gather_jobs=%llu gather_reads=%llu gather_diff=%llu\n",
                            swap, so_fast_mode_, so_spec_mode_, y.ph_key_ns / 1e3, y.ph_in_ns / 1e3, y.ph_uni_ns / 1e3,
                            y.ph_land_ns / 1e3, (unsigned long long)y.key_hits, (unsigned long long)y.key_misses,
                            (unsigned long long)y.key_mismatch, (unsigned long long)y.fast_jobs,
                            (unsigned long long)y.fast_words, (unsigned long long)y.fast_diff,
                            (unsigned long long)y.spec_jobs, (unsigned long long)y.spec_built,
                            (unsigned long long)y.spec_generic, (unsigned long long)y.ops_run,
                            (unsigned long long)y.ops_generic, (unsigned long long)y.slots_run,
                            (unsigned long long)y.slots_generic, (unsigned long long)y.verify_words,
                            (unsigned long long)y.verify_diff, (unsigned long long)y.verify_refused,
                            (unsigned long long)y.inline_seen, (unsigned long long)y.inline_checked,
                            (unsigned long long)y.inline_words, (unsigned long long)y.inline_diff, so_gather_mode_,
                            (unsigned long long)y.gather_jobs, (unsigned long long)y.gather_reads,
                            (unsigned long long)y.gather_diff);
            so_yarn_ = {};
        }
        const uint64_t ok = s.kernels_ok, rejected = s.kernels_rejected;
        s = {};
        s.kernels_ok = ok;
        s.kernels_rejected = rejected;
    }

    // yoshidraw NWIIU_SO_BATCH (so_batch.h): only the live render thread
    // batches; synchronous mode keeps one round trip per stream-out draw.
    bool so_batching() const { return so_batch_mode_ != 0 && current_live_ != nullptr && gpu_; }
    bool so_gpu_active() const {
        return so_gpu_on_ && so_batch_mode_ == 1 && so_hoist_depth_ == 0 && so_batching() &&
               gpu_->so_gpu_supported();
    }
    static uint32_t so_out_dwords(const Gx2StreamOutState& so, uint32_t vertices) {
        uint32_t out = 0;
        for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b)
            if ((so.draw_mask & (1u << b)) != 0) out += vertices * (so.draw_stride[b] / 4u);
        return out;
    }
    // yoshidraw2 NWIIU_SO_GPU chain: every input slot that reads pending
    // records must be one gather (sobatch::plan_gather Ok) into its slot of
    // the job's input (vertices x slots vec4); false = flush as before.
    bool so_chain_plan(const Gx2State& state, const StreamOutKernel& k, uint32_t first, uint32_t vertices,
                       uint32_t slots, std::vector<sobatch::Gather>& chain) {
        for (uint32_t slot = 0; slot < slots; ++slot) {
            const auto& in = k.inputs[slot];
            if (in.buffer >= state.attribute_buffers.size()) return false;
            const auto& source = state.attribute_buffers[in.buffer];
            if (!source.valid || !so_batch_.overlaps(source.address, source.size)) continue;
            const uint32_t available = source.stride == 0 ? 0u : source.size / source.stride;
            sobatch::Gather g;
            const auto serve = sobatch::plan_gather(
                so_batch_.jobs(), source.address, source.stride, in.offset,
                drawprep::wide_components(in.data_format), drawprep::element_bytes(in.data_format),
                in.endian, first, vertices, available, g);
            ++so_stats_.chain_serves[serve];
            if (serve == sobatch::ServeNotPending) continue;
            if (serve != sobatch::ServeOk) return false;
            g.dst_dword = slot * 4u;
            g.dst_stride_dw = slots * 4u;
            chain.push_back(g);
        }
        return true;
    }
    void so_batch_reset() {
        so_batch_.clear();
        so_pending_min_.store(0, std::memory_order_seq_cst);
        if (so_batch_gpu_ && gpu_) gpu_->so_gpu_drop();
        so_gpu_draw_ = false;
    }
    void so_flush(sobatch::Reason why) {
        if (so_batch_.empty()) return;
        // nxresolves2 profile: stream-out flush wall on the render thread (s2_so_ms/f)
        struct S2SoMark {
            WiiURenderer& r;
            uint64_t t0;
            ~S2SoMark() {
                if (t0 != 0) r.s2k_.r_so_ns += resolve::now_ns() - t0;
            }
        } s2_so_mark{*this, s2_.profile && ra_thread_.get_id() != std::this_thread::get_id() ? resolve::now_ns() : 0};
        cpprof::EventScope cp_so(cpprof::EvSo);
        cpprof::count(cpprof::SoWaits);
        const uint64_t t0 = cpprof::now_ns();
        std::vector<uint32_t> out;
        bool ok = true;
        try {
            if (so_test_) {  // NWIIU_RFG_SOJOB (tests): records from a fixed pattern, no kernel
                out.resize(so_batch_.out_dwords());
                ++so_test_flushes_;  // each flush writes other records (a stale read changes the draw)
                for (size_t i = 0; i < out.size(); ++i)
                    out[i] = 0x3F800000u + static_cast<uint32_t>(((i + so_test_flushes_ * 7u) * 2654435761u) & 0xFFFFu);
            } else
            out = so_batch_gpu_ ? gpu_->so_gpu_collect(so_batch_.out_dwords())
                                : gpu_->run_stream_out_batch(so_batch_.jobs(), so_batch_.out_dwords(), so_batch_mode_ == 2);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "STREAM-OUT batch of %zu failed: %s\n", so_batch_.size(), e.what());
            ok = false;
            if (so_batch_gpu_) gpu_->so_gpu_drop();
        }
        if (ok) {
            for (const auto& job : so_batch_.jobs()) {
                for (uint32_t i = 0; i < job.write_count; ++i) {
                    const auto& w = job.writes[i];
                    const auto* bytes = reinterpret_cast<const uint8_t*>(out.data() + w.out_dword);
                    image_.memory.write_bytes(w.address, std::span<const uint8_t>(bytes, w.bytes), 0); wgen::note_write(w.address, w.bytes, wgen::kSrcStreamOut);
                    stream_cache_.invalidate_range(w.address, w.address + w.bytes);
                    if (so_audit_) so_audit_land(job.vs, job.ticket, job.uni_fnv, w.address, bytes, w.bytes);
                }
                ++so_draws_;
                cpprof::count(cpprof::SoDraws);
            }
        }
        so_stats_.jobs += so_batch_.size();
        ++so_stats_.flushes;
        ++so_stats_.reasons[why];
        so_stats_.wait_ns += cpprof::now_ns() - t0;
        so_spike_ns_ += cpprof::now_ns() - t0;
        so_batch_.clear();
        so_pending_min_.store(0, std::memory_order_seq_cst);  // sogpu: records are in guest memory
        so_gpu_draw_ = false;
    }
    // sogpu NWIIU_SO_AUDIT: landed records, in landing (= job) order.
    void so_audit_land(uint32_t vs, uint64_t ticket, uint64_t uni, uint32_t address, const uint8_t* bytes,
                       uint32_t size) {
        const uint64_t out = so_fnv(bytes, size, 0xcbf29ce484222325ull);
        so_audit_hash_ = so_fnv(&address, 4, so_audit_hash_);
        so_audit_hash_ = so_fnv(&out, 8, so_audit_hash_);
        ++so_audit_jobs_;
        so_audit_bytes_ += size;
        if (swap_count_ >= so_audit_jobs_window_.first && swap_count_ <= so_audit_jobs_window_.second)
            std::fprintf(stderr, "SO-AJ swap=%llu t=%llu vs=%08X at=%08X+%u uni=%016llx out=%016llx\n",
                         static_cast<unsigned long long>(swap_count_), static_cast<unsigned long long>(ticket), vs,
                         address, size, static_cast<unsigned long long>(uni), static_cast<unsigned long long>(out));
    }
    void so_audit_swap() {
        std::fprintf(stderr, "SO-AUDIT swap=%llu landed=%llu bytes=%llu out=%016llx\n",
                     static_cast<unsigned long long>(swap_count_), static_cast<unsigned long long>(so_audit_jobs_),
                     static_cast<unsigned long long>(so_audit_bytes_), static_cast<unsigned long long>(so_audit_hash_));
        so_audit_hash_ = 0xcbf29ce484222325ull;
        so_audit_jobs_ = so_audit_bytes_ = 0;
    }
    // yoshidraw NWIIU_SO_HOIST=<depth> (needs NWIIU_SO_BATCH): after queueing a
    // stream-out draw, queue the stream-out of the following queued draw
    // commands too (in order, each under its own snapshot view), so the yarn
    // draws in between find all their records in ONE flush. Stops at the first
    // non-draw command (clears, copies, surface ops, swaps may move memory),
    // at a stream-out draw that reads a pending record, or after `depth`.
    void so_hoist() {
        if (current_view_ == nullptr || live_shadow_ || movie_active()) return;
        uint64_t next = so_hoisted_.empty() ? current_ticket_ : so_hoisted_.back();
        const uint8_t* base = live_snap_ ? live_snap_->base() : nullptr;
        so_hoist_reads_.clear();
        for (size_t i = 1; i <= so_hoist_depth_; ++i) {
            auto* c = live_ring_->peek_ahead(i);
            if (c == nullptr || c->surface || c->event != Gx2Event::draw) break;
            const uint64_t ticket = current_ticket_ + i;
            const auto& st = c->state;
            if (ticket <= next) continue;  // queued by an earlier hoist (no draw reads)
            if (st.stream_out.draw_mask == 0) {
                // a draw the hoisted records must not overtake (write-after-read)
                sobatch::add_draw_reads(st, so_hoist_reads_);
                continue;
            }
            if (!st.color_buffers[0].valid) break;
            if (sobatch::writes_overlap(st.stream_out, so_hoist_reads_)) break;
            const rthread::SnapView v(c->snaps.data(), c->snaps.size(), base, &so_hoist_sorted_,
                                      c->targets.data(), c->target_count);
            const auto* saved_live = current_live_;
            current_live_ = c;
            mem_.overlay(&v);
            bool queued = false;
            try {
                queued = run_stream_out(st, true);
            } catch (...) {
                mem_.overlay(current_view_);
                current_live_ = saved_live;
                throw;
            }
            mem_.overlay(current_view_);
            current_live_ = saved_live;
            if (!queued) break;
            so_hoisted_.push_back(ticket);
            next = ticket;
            ++so_stats_.hoisted;
        }
    }
    void so_report(unsigned long long swap) {
        if (so_batch_mode_ == 0 || so_stats_.flushes == 0) return;
        std::string reasons;
        for (uint32_t i = 0; i < sobatch::kReasons; ++i) {
            char text[48];
            std::snprintf(text, sizeof text, " %s=%llu", sobatch::kReasonNames[i],
                          static_cast<unsigned long long>(so_stats_.reasons[i]));
            reasons += text;
        }
        if (so_gpu_on_) {
            reasons += " gpu_draws=" + std::to_string(so_stats_.served_draws);
            static const char* const kCls[8] = {"attr", "index", "vuni", "puni", "vtex", "ptex", "inst", "sodraw"};
            reasons += " flushed_by";
            for (uint32_t i = 0; i < 8; ++i)
                reasons += std::string(" ") + kCls[i] + "=" + std::to_string(so_stats_.read_classes[i]);
            static const char* const kSite[8] = {"kdep", "draw", "fallback", "norange", "plan", "soft", "kdep_attr", "kdep_block"};
            reasons += " chained=" + std::to_string(so_stats_.chained_jobs) + " chain_in";
            for (uint32_t i = 0; i < sobatch::kServes; ++i)
                reasons += std::string(" ") + sobatch::kServeNames[i] + "=" + std::to_string(so_stats_.chain_serves[i]);
            reasons += " read_at";
            for (uint32_t i = 0; i < 8; ++i)
                reasons += std::string(" ") + kSite[i] + "=" + std::to_string(so_stats_.read_sites[i]);
            for (uint32_t i = 0; i < sobatch::kServes; ++i)
                reasons += std::string(" in_") + sobatch::kServeNames[i] + "=" + std::to_string(so_stats_.serves[i]);
            if (gpu_) {
                const auto g = gpu_->so_gpu_stats();
                reasons += " segs=" + std::to_string(g.segments) + " gathers=" + std::to_string(g.gathers) +
                           " chain_jobs=" + std::to_string(g.chained) + " chain_gathers=" + std::to_string(g.chain_gathers) +
                           " pool=" + std::to_string(g.pool) + "/" + std::to_string(g.pool_bytes >> 10) + "k";
            }
        }
        framelog::print("SO-BATCH swap=%llu jobs=%llu hoisted=%llu flushes=%llu jobs_per_flush=%.2f ms_per_flush=%.3f%s\n",
                        swap, static_cast<unsigned long long>(so_stats_.jobs),
                        static_cast<unsigned long long>(so_stats_.hoisted),
                        static_cast<unsigned long long>(so_stats_.flushes),
                        static_cast<double>(so_stats_.jobs) / static_cast<double>(so_stats_.flushes),
                        so_stats_.wait_ns / 1e6 / static_cast<double>(so_stats_.flushes), reasons.c_str());
        so_stats_ = {};
    }

    void draw(const Gx2State& state) {
        ++load_draws_;  // nxslow NWIIU_BOOT_CARD: draws since the previous swap
        framecost::Scope draw_cost(framecost::Draw);
        // yoshidraw NWIIU_SO_BATCH: pending stream-out records this draw (or
        // this stream-out draw's own inputs) read must be in memory first.
        bool so_hoisted = false;
        while (!so_hoisted_.empty() && so_hoisted_.front() < current_ticket_) so_hoisted_.pop_front();
        if (current_live_ != nullptr && !so_hoisted_.empty() && so_hoisted_.front() == current_ticket_) {
            so_hoisted_.pop_front();
            so_hoisted = true;  // yoshidraw NWIIU_SO_HOIST: its stream-out already queued
        }
        // A primitive the GPU path skips (stream-out point lists) reads nothing
        // here; a stream-out draw's own inputs are checked in run_stream_out.
        const bool reads = drawprep::triangle_expandable(state.last_draw.mode) ||
                           draws_lines(state.last_draw.mode);
        so_gpu_draw_ = false;
        if (reads && !so_batch_.empty() && so_batch_.reads_pending(state)) {
            // yoshidraw2 NWIIU_SO_GPU: attribute reads may be served by gathers
            // (decided per input in gpu_draw); anything else still flushes.
            if (so_gpu_draws_ && so_batch_gpu_ && so_gpu_active() && state.last_draw.instances <= 1 &&
                state.stream_out.draw_mask == 0 &&
                !so_batch_.reads_pending_nonattr(state)) {
                so_gpu_draw_ = true;
            } else {
                if (so_gpu_on_) {
                    const uint32_t m = so_batch_.pending_classes(state);
                    for (uint32_t i = 0; i < 6; ++i) so_stats_.read_classes[i] += (m >> i) & 1u;
                    so_stats_.read_classes[6] += state.last_draw.instances > 1;
                    so_stats_.read_classes[7] += state.stream_out.draw_mask != 0;
                }
                ++so_stats_.read_sites[1];
                std::optional<RaLock> so_lock;
                if (ra_ != nullptr) {  // nxresolve1: a barrier (ra_so_pending); a resolved ticket here would be stale
                    if (!ra_held_ && ra_->resolved() >= current_ticket_ && ra_->counters().bad++ < 16)
                        std::fprintf(stderr, "nxresolve-bad swap=%llu ticket=%llu what=so-flush-after-resolve\n",
                                     static_cast<unsigned long long>(swap_count_),
                                     static_cast<unsigned long long>(current_ticket_));
                    so_lock.emplace(*this);
                }
                so_flush(sobatch::Read);
            }
        }
        if (state.stream_out.draw_mask != 0 && !so_hoisted) {
            run_stream_out(state);
            if (so_hoist_depth_ != 0 && so_batching()) so_hoist();
        }
        if (so_test_) so_test_draw(state);  // tests: pretend stream-out jobs
        if (const char* render = NWII_CACHED_GETENV("NWIIU_GPU_RENDER_SWAP");
            render != nullptr &&
            swap_count_ != std::strtoull(render, nullptr, 10)) {
            return;
        }
        if (const char* skip = NWII_CACHED_GETENV("NWIIU_GPU_SKIP_TO_SWAP");
            skip != nullptr &&
            swap_count_ < std::strtoull(skip, nullptr, 10)) {
            return;
        }
        if (!state.color_buffers[0].valid) {
            // wwhd4: a draw with no colour buffer 0 (a depth-only pass on a
            // context that never set one) is not executed; say so in traces.
            if (visual_trace_active()) {
                std::fprintf(stderr, "VISDRAW-NOCB swap=%llu d=%llu ps=%08X vs=%08X cnt=%u",
                             static_cast<unsigned long long>(swap_count_),
                             static_cast<unsigned long long>(state.draw_count),
                             state.pixel_shader_address, state.vertex_shader_address,
                             state.last_draw.count);
                if (state.depth_buffer_address != 0) {
                    const uint32_t db = state.depth_buffer_address;
                    const auto ds = surface(db);
                    std::fprintf(stderr, " depth=%08X/%X/%ux%u dview=%u,%u,%u ddim=%u,%u",
                                 ds.image, ds.format, ds.width, ds.height,
                                 mem_.read32(db + 0x74, 0), mem_.read32(db + 0x78, 0),
                                 mem_.read32(db + 0x7C, 0), mem_.read32(db, 0),
                                 mem_.read32(db + 0x0C, 0));
                }
                std::fputc('\n', stderr);
            }
            return;
        }
        flightrec::rec_verbose(
            flightrec::EvDraw, state.vertex_shader_address,
            state.pixel_shader_address, state.fetch_shader_address,
            uint64_t{state.last_draw.mode} << 48 |
                uint64_t{state.last_draw.count & 0xFFFFu} << 32 |
                state.color_buffers[0].args[0]);
        trace_shader(state);
        auto& output = target(state.color_buffers[0].args[0]);
        if (gpu_draw(state, output.texture) ||
            !gx2_color_writes_enabled(state.cb_color_control)) {
            so_gpu_draw_ = false;
            return;
        }
        // yoshidraw2: the software path reads guest memory
        if (so_gpu_draw_) { so_gpu_draw_ = false; ++so_stats_.read_sites[5]; so_flush(sobatch::Read); }
        const auto& attribute = state.attribute_buffers[0];
        if (!drawprep::software_triangle_candidate(
                attribute.valid, attribute.stride, state.last_draw.mode,
                state.last_draw.count)) {
            return;
        }
        const auto source_indices = draw_indices(state.last_draw);
        const auto indices = triangle_indices(state.last_draw.mode, source_indices);
        if (indices.empty()) return;

        // sync_gpu_target releases the original GPU texture. Round-tripping
        // a float target through the SDL RGBA8 surface loses its encoding.
        // Never do that for a draw the software path cannot submit.
        ++load_fallback_draws_;  // pmload: the 2D software fallback ran (garbage source)
        async_software_used_.store(true, std::memory_order_relaxed);
        sync_gpu_target(color_surface(state.color_buffers[0].args[0]),
                        output.texture);
        apply_pending_clear(output.texture);
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            (state.draw_count <= 40 || state.draw_count % 2000 == 0)) {
            const auto value = color_surface(state.color_buffers[0].args[0]);
            std::fprintf(
                stderr,
                "DRAWTGT draw#%llu tex=%p image=%08X %ux%u "
                "ab=%08X+%u/%u mode=%u count=%u indices=%08X type=%u\n",
                static_cast<unsigned long long>(state.draw_count),
                static_cast<void*>(output.texture), value.image, value.width,
                value.height, state.attribute_buffers[0].address,
                state.attribute_buffers[0].size,
                state.attribute_buffers[0].stride, state.last_draw.mode,
                state.last_draw.count, state.last_draw.indices,
                state.last_draw.index_type);
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            state.last_draw.mode == 0x13 && quad_logs_ < 24) {
            ++quad_logs_;
            const auto& ab = state.attribute_buffers[0];
            std::fprintf(stderr, "QUADVERT draw#%llu ab=%08X stride=%u",
                         static_cast<unsigned long long>(state.draw_count),
                         ab.address, ab.stride);
            const uint32_t floats =
                std::min<uint32_t>(16, ab.size / 4);
            for (uint32_t i = 0; i < floats; ++i) {
                std::fprintf(stderr, " %g",
                             as_float(mem_.read32(
                                 ab.address + i * 4, 0)));
            }
            std::fprintf(stderr, " tex=%08X\n",
                         state.pixel_texture_addresses[0]);
        }
        const uint32_t buffer_vertex_count = attribute.size / attribute.stride;
        const float normalized_scale =
            state.last_draw.count == 3 && buffer_vertex_count == 4 ? 2.0f
                                                                   : 1.0f;
        uint32_t vertex_count = buffer_vertex_count;
        for (const int index : indices) {
            vertex_count =
                std::max(vertex_count, static_cast<uint32_t>(index) + 1u);
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            state.draw_count <= 40) {
            std::fprintf(stderr, "DRAWARGS draw#%llu vertices=%u source=",
                         static_cast<unsigned long long>(state.draw_count),
                         vertex_count);
            for (uint32_t index : source_indices) {
                std::fprintf(stderr, "%u,", index);
            }
            std::fprintf(stderr, " texture=%08X\n",
                         state.pixel_texture_addresses[0]);
        }
        std::vector<SDL_Vertex> vertices(vertex_count);
        for (uint32_t index = 0; index < vertex_count; ++index) {
            const uint32_t address =
                attribute.address + index * attribute.stride;
            const float x = as_float(mem_.read32(address, 0));
            const float y = as_float(mem_.read32(address + 4, 0));
            float screen_x;
            float screen_y;
            float u;
            float v;
            if (attribute.stride == 8) {
                screen_x = x * output.width * normalized_scale;
                screen_y = y * output.height * normalized_scale;
                u = x * normalized_scale;
                v = y * normalized_scale;
            } else {
                screen_x = (x * 0.5f + 0.5f) * output.width;
                screen_y = (0.5f - y * 0.5f) * output.height;
                u = as_float(mem_.read32(address + 24, 0));
                v = as_float(mem_.read32(address + 28, 0));
            }
            vertices[index] = {
                {screen_x, screen_y},
                {1.0f, 1.0f, 1.0f, 1.0f},
                {u, v},
            };
        }
        SDL_Texture* texture;
        {
            const uint32_t address = state.pixel_texture_addresses[0];
            TextureView view(texture_view_, state.pixel_bindings.get(0, address));
            texture = sampled_texture(address);
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            overlay_logs_ < 64) {
            for (size_t slot = 0;
                 slot < state.pixel_texture_addresses.size(); ++slot) {
                if (state.pixel_texture_addresses[slot] == 0) {
                    continue;
                }
                const auto bound =
                    pixel_surface(state, slot);
                if (bound.image != 0x1EBDE000u) {
                    continue;
                }
                ++overlay_logs_;
                const auto out_surface =
                    color_surface(state.color_buffers[0].args[0]);
                std::fprintf(stderr,
                             "OVERLAYDRAW draw#%llu slot=%zu out=%08X/%ux%u "
                             "mode=%u count=%u stride=%u v0=(%g,%g)\n",
                             static_cast<unsigned long long>(
                                 state.draw_count),
                             slot, out_surface.image, output.width,
                             output.height, state.last_draw.mode,
                             state.last_draw.count, attribute.stride,
                             as_float(mem_.read32(
                                 attribute.address, 0)),
                             as_float(mem_.read32(
                                 attribute.address + 4, 0)));
                break;
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            color_surface(state.color_buffers[0].args[0]).image == 0xF5807800u &&
            composite_logs_ < 24) {
            ++composite_logs_;
            const auto tex_surface =
                state.pixel_texture_addresses[0] != 0
                    ? surface(state.pixel_texture_addresses[0])
                    : Surface{};
            std::string slots;
            for (size_t slot = 0;
                 slot < state.pixel_texture_addresses.size(); ++slot) {
                if (state.pixel_texture_addresses[slot] != 0) {
                    const auto bound =
                        pixel_surface(state, slot);
                    char buffer[64];
                    std::snprintf(buffer, sizeof(buffer), " t%zu=%08X/%ux%u",
                                  slot, bound.image, bound.width,
                                  bound.height);
                    slots += buffer;
                }
            }
            std::fprintf(
                stderr,
                "COMPOSITE draw#%llu out=%ux%u self=%d verts=%zu idx=%zu%s\n",
                static_cast<unsigned long long>(state.draw_count),
                output.width, output.height,
                texture == output.texture ? 1 : 0, vertices.size(),
                indices.size(), slots.c_str());
        }
        if (texture == output.texture) {
            if (feedback_target_.texture == nullptr ||
                feedback_target_.width != output.width ||
                feedback_target_.height != output.height) {
                SDL_DestroyTexture(feedback_target_.texture);
                feedback_target_ = {
                    SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32,
                                      SDL_TEXTUREACCESS_TARGET,
                                      static_cast<int>(output.width),
                                      static_cast<int>(output.height)),
                    output.width,
                    output.height,
                };
                if (feedback_target_.texture == nullptr ||
                    !SDL_SetTextureScaleMode(feedback_target_.texture,
                                             SDL_SCALEMODE_LINEAR)) {
                    fail("SDL GX2 feedback target");
                }
            }
            if (!SDL_SetTextureBlendMode(output.texture, SDL_BLENDMODE_NONE) ||
                !SDL_SetRenderTarget(renderer_, feedback_target_.texture) ||
                !SDL_RenderTexture(renderer_, output.texture, nullptr,
                                   nullptr) ||
                !SDL_SetTextureBlendMode(output.texture,
                                         SDL_BLENDMODE_BLEND)) {
                fail("SDL GX2 feedback copy");
            }
            texture = feedback_target_.texture;
        }
        if (!SDL_SetRenderTarget(renderer_, output.texture) ||
            !SDL_RenderGeometry(renderer_, texture, vertices.data(),
                                static_cast<int>(vertices.size()),
                                indices.data(),
                                static_cast<int>(indices.size()))) {
            const auto max_index =
                indices.empty()
                    ? 0
                    : *std::max_element(indices.begin(), indices.end());
            throw std::runtime_error(
                "SDL GX2 draw: " + std::string{SDL_GetError()} +
                " [draw#" + std::to_string(state.draw_count) +
                " mode=" + std::to_string(state.last_draw.mode) +
                " count=" + std::to_string(state.last_draw.count) +
                " offset=" + std::to_string(state.last_draw.offset) +
                " vertices=" + std::to_string(vertices.size()) +
                " max_index=" + std::to_string(max_index) +
                " ab0_size=" + std::to_string(attribute.size) +
                " ab0_stride=" + std::to_string(attribute.stride) + "]");
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            color_surface(state.color_buffers[0].args[0]).image == 0xF5807800u &&
            probe_logs_ < 8) {
            ++probe_logs_;
            SDL_SetRenderTarget(renderer_, output.texture);
            const SDL_Rect probe{static_cast<int>(output.width / 2),
                                 static_cast<int>(output.height / 2), 4, 4};
            if (SDL_Surface* shot = SDL_RenderReadPixels(renderer_, &probe);
                shot != nullptr) {
                const auto* px = static_cast<const uint8_t*>(shot->pixels);
                std::fprintf(stderr,
                             "PROBE draw#%llu fmt=%s px=%02X%02X%02X%02X\n",
                             static_cast<unsigned long long>(
                                 state.draw_count),
                             SDL_GetPixelFormatName(shot->format), px[0],
                             px[1], px[2], px[3]);
                SDL_DestroySurface(shot);
            }
        }
    }

    static bool swap_log_on() {
        static const bool on = mrt_active_enabled(NWII_CACHED_GETENV("NWIIU_SWAP_LOG"));
        return on;
    }
    static uint64_t exit_swap_target() {
#if defined(NWIIU_PLATFORM_SWITCH)
        // nx_main owns this boundary. A renderer-side _Exit would tear
        // down libnx under the worker threads and lose the last samples.
        return 0;
#else
        static const uint64_t value = parse_exit_swap(NWII_CACHED_GETENV("NWIIU_EXIT_SWAP"));
        return value;
#endif
    }
    // NWIIU_COMP_REPLICATE=<hex mask>: 1 = R8/BC4 replicate R (also "1"), bit1 = BC5 alpha reads G.
    static uint32_t comp_replicate_mask() {
        static const uint32_t mask = [] {
            return envparse::hex_mask(NWII_CACHED_GETENV("NWIIU_COMP_REPLICATE"), 3u, 0u);
        }();
        return mask;
    }
    static bool comp_replicate_on() { return comp_replicate_mask() != 0; }
    static bool mrt_blend_on() {
        static const bool on = mrt_active_enabled(NWII_CACHED_GETENV("NWIIU_MRT_BLEND"));
        return on;
    }
    static bool scan_srgb_on() {
        static const bool on = scan_srgb_enabled(NWII_CACHED_GETENV("NWIIU_SCAN_SRGB"));
        return on;
    }
    uint32_t scan_formats_logged_{};

    // pmflick: NWIIU_FRAME_DUMP_FROM / _TO restrict dumps to a swap window (the
    // skip-to-swap region otherwise dumps thousands of empty frames), and
    // NWIIU_FRAME_DUMP_CROP=x,y,w,h writes only that rectangle of the scan frame.
    static bool frame_dump_window_open(uint64_t swap) {
        // nxspeed2 NWIIU_FRAME_DUMP_SCRIPT=1: dump only at the pad script's CAPTURE points (progress-relative,
        // pad_script.h); use with NWIIU_FRAME_DUMP_INTERVAL=1.
        static const bool script = envparse::flag(NWII_CACHED_GETENV("NWIIU_FRAME_DUMP_SCRIPT"));
        if (script) return pad_script_capture_at(static_cast<uint32_t>(swap)) >= 0;
        static const uint64_t from = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP_FROM");
            return v ? std::strtoull(v, nullptr, 10) : uint64_t{0};
        }();
        static const uint64_t to = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP_TO");
            return v ? std::strtoull(v, nullptr, 10) : ~uint64_t{0};
        }();
        return swap >= from && swap <= to;
    }
    struct FrameDumpCrop {
        bool valid{};
        uint32_t x{}, y{}, w{}, h{};
    };
    static FrameDumpCrop frame_dump_crop(uint32_t width, uint32_t height,
                                         uint32_t k = 1) {
        static const FrameDumpCrop parsed = [] {
            FrameDumpCrop c;
            const char* v = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP_CROP");
            unsigned x = 0, y = 0, w = 0, h = 0;
            if (v && std::sscanf(v, "%u,%u,%u,%u", &x, &y, &w, &h) == 4 &&
                w > 0 && h > 0) {
                c.valid = true;
                c.x = x; c.y = y; c.w = w; c.h = h;
            }
            return c;
        }();
        FrameDumpCrop c = parsed;
        // pmload: the crop is given in guest pixels; a NWIIU_RES_SCALE frame is k x larger.
        c.x *= k; c.y *= k; c.w *= k; c.h *= k;
        if (c.valid && (c.x + c.w > width || c.y + c.h > height)) {
            c.valid = false;
        }
        return c;
    }
    static int scan_async_level_on() {
        static const int level =
            scan_async_level(NWII_CACHED_GETENV("NWIIU_SCAN_ASYNC"));
        return level;
    }

    // Resolves the oldest in-flight scan readback: encode + upload into its
    // scan texture. Blocks on the fence only when `wait` is set.
    bool scan_async_resolve_oldest(bool wait) {
        return nwii::runtime::scan_async_resolve_oldest(
            scan_ring_, wait,
            [&](std::size_t i) { return gpu_->async_read_ready(scan_slots_[i].read); },
            [&](std::size_t i) { scan_async_resolve_slot(i); });
    }
    void scan_async_resolve_slot(std::size_t index) {
        auto& slot = scan_slots_[index];
        auto& destination = scan_targets_[slot.scan_target];
        const bool keep = destination.texture != nullptr &&
                          destination.width == slot.width * slot.up &&
                          destination.height == slot.height * slot.up &&
                          destination.static_texture;
        gpu_->finish_download_async(
            slot.read, [&](const uint8_t* raw, size_t) {
                if (!keep) {
                    return;  // the scan target was resized meanwhile
                }
                if (slot.plain) {
                    // NWIIU_SCAN_ASYNC=2: RGBA8 texels are the presented bytes
                    // (the sync path's download + no transfer).
                    const size_t bytes = static_cast<size_t>(slot.width) * slot.height * 4;
                    destination.pixels.resize(bytes);
                    std::memcpy(destination.pixels.data(), raw, bytes);
                } else if (scan_copy_fast_on()) {
                    // heapscan: same bytes, reused buffer, row bands in parallel
                    encode_raw_to_srgb_rgba8_into(
                        slot.format, slot.bytes_per_texel, raw,
                        static_cast<size_t>(slot.width) * slot.height,
                        destination.pixels, kScanCopyBands);
                } else {
                    destination.pixels = encode_raw_to_srgb_rgba8(
                        slot.format, slot.bytes_per_texel, raw,
                        static_cast<size_t>(slot.width) * slot.height);
                }
                destination.present = present_upscale(slot.width, slot.height, slot.up,
                                                       destination.pixels);
            }, scan_timing_ ? &scan_cost_.fence_ns : nullptr);
        if (keep && destination.present == nullptr &&
            !upload_scan_rgba8(destination.texture, destination.pixels, scan_streaming_enabled())) {
            fail("SDL GPU scan async upload");
        }
        if (keep) {
            ++destination.revision;
            destination.source_swap = slot.source_swap;
        }
    }
    // Brings the scan textures/pixels fully up to date (frame dumps, shutdown,
    // any synchronous scan writer).
    void scan_async_drain() {
        if (scan_async_level_on() == 4) scan_pair_.synchronize();
        nwii::runtime::scan_async_drain(
            scan_ring_,
            [&](std::size_t i) { return gpu_->async_read_ready(scan_slots_[i].read); },
            [&](std::size_t i) { scan_async_resolve_slot(i); });
    }

    static bool scan_skip_drc_on() {
        static const bool on = scan_srgb_enabled(
            NWII_CACHED_GETENV("NWIIU_SCAN_SKIP_DRC"));
        return on;
    }

    // The SDL texture owns its SDL_GPUTexture. Never release the handle or
    // route a CPU upload through it. No raw pointer survives a resize.
    static void release_scan_texture(Target& destination) {
        destination.direct = nullptr;
        SDL_DestroyTexture(destination.texture);
        destination.texture = nullptr;
    }

    // The sampled attachment is linear UNORM or packed float. Reuse the existing shader
    // which writes sRGB-encoded bytes to an RGBA8 UNORM target. Both the TV
    // and the GamePad must snapshot at copy time, on the shared SDL queue.
    void encode_direct_scan(const WiiUGpu::Texture& source, WiiUGpu::Texture output) {
        WiiUGpu::Raster raster;
        raster.key = (uint64_t{1} << 63) | (uint64_t{0xF} << 34);
        constexpr std::array<uint32_t, 4> zero{};
        constexpr std::array<uint32_t, 3> indices{0, 1, 2};
        const std::array<WiiUGpu::Texture, 1> sampled{source};
        gpu_->draw({0xD0D0D0D0u, 0xD0D0D0D5u, 0u}, rgba8_view_shader<true>(),
                   output, {}, indices, zero, zero, {}, sampled, {}, &raster);
    }

    bool direct_scan(Target& destination, const WiiUGpu::Texture& source,
                     const DirectScan& scan) {
#if SDL_VERSION_ATLEAST(3, 4, 0)
        if (!scan.eligible() || !source.handle) return false;
#if !defined(__SWITCH__)
        // A downscaled source needs a stretch blit; only the Switch shim's scan
        // textures are known to take one. Elsewhere use the readback path.
        if (source.down > 1) return false;
#endif
        if (!scan.reuse_gpu(destination.direct != nullptr, destination.width, destination.height) ||
            (scan.encode_linear && SDL_GetNumberProperty(
                SDL_GetTextureProperties(destination.texture), SDL_PROP_TEXTURE_ACCESS_NUMBER,
                SDL_TEXTUREACCESS_STATIC) != SDL_TEXTUREACCESS_TARGET)) {
            SDL_Texture* texture = scan.encode_linear
                ? SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                                    static_cast<int>(scan.width), static_cast<int>(scan.height))
                : create_scan_texture(renderer_, static_cast<int>(scan.width),
                                      static_cast<int>(scan.height), false);
            auto* handle = texture ? static_cast<SDL_GPUTexture*>(SDL_GetPointerProperty(
                SDL_GetTextureProperties(texture), SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr))
                : nullptr;
            if (!handle || texture->format != SDL_PIXELFORMAT_RGBA32 ||
                SDL_GetGPUTextureFormatFromPixelFormat(texture->format) !=
                    SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM ||
                SDL_GetNumberProperty(SDL_GetTextureProperties(texture),
                                      SDL_PROP_TEXTURE_COLORSPACE_NUMBER, 0) != SDL_COLORSPACE_SRGB ||
                !SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE) ||
                !SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR)) {
                SDL_DestroyTexture(texture);
                scan_direct_ = false;
                std::fprintf(stderr, "SCAN-DIRECT unsupported texture, using CPU copies\n");
                return false;
            }
            release_scan_texture(destination);
            destination.texture = texture;
            destination.direct = handle;
            destination.width = scan.width;
            destination.height = scan.height;
            destination.static_texture = true;
        }
        // Record a snapshot at copy time, before the guest can draw over its
        // source. Submit on the shared queue before SDL can sample the result
        // or another copy can replace the texture. No CPU fence is required.
        {
            CostScope cost(scan_timing_ ? &scan_cost_.submit_ns : nullptr);
            WiiUGpu::Texture output{destination.direct, scan.width, scan.height, HostFormat::rgba8};
            if (scan.encode_linear) encode_direct_scan(source, output);
            else if (source.down > 1) gpu_->blit_stretch(source, output);
            else gpu_->copy(source, output);
            gpu_->flush();
        }
        destination.present = nullptr;
        destination.pixels.clear();
        ++destination.revision;
        destination.source_swap = swap_count_ + 1;
        return true;
#else
        (void)destination;
        (void)source;
        (void)scan;
        return false;
#endif
    }

    void copy_to_scan(const Gx2State& state) {
        const uint32_t descriptor = state.last_scan_copy.args[0];
        const uint32_t scan_target = state.last_scan_copy.args[1];
        if (descriptor == 0 || scan_target >= scan_targets_.size()) {
            return;
        }
        if (scan_target == 1) {
            load_tv_copied_ = true;  // pmload: the TV scan target got a frame this swap
        }
        // pmspeed NWIIU_SCAN_SKIP_DRC=1: nothing presents or dumps the GamePad
        // scan target when it is hidden and NWIIU_DRC_DUMP is absent, so its
        // GPU readback (a device-wide wait + CPU encode, ~half of the scan
        // copy cost) is skipped.
        if (skip_hidden_scan(scan_target, scan_skip_drc_on(), gamepad_display_.visible(),
                             NWII_CACHED_GETENV("NWIIU_DRC_DUMP") != nullptr)) {
            return;
        }
        const auto value = surface(descriptor);
        resolve_rgba8_view(target_key(value));
        if (gpu_copy_on_) {
            flush_gpu_clear(target_key(value));
        }
        if (visual_trace_on_ && visual_trace_active()) {
            const auto stamp = gpu_write_stamps_.find(value.image);
            const auto last = stamp == gpu_write_stamps_.end()
                                  ? std::pair<uint64_t, uint64_t>{} : stamp->second;
            std::fprintf(stderr,
                         "VISSCAN swap=%llu scan=%u image=%08X %ux%u fmt=%X pitch=%u "
                         "mode=%u gpu=%u last=%llu/%llu\n",
                         static_cast<unsigned long long>(swap_count_), scan_target,
                         value.image, value.width, value.height, value.format, value.pitch,
                         value.mode, unsigned(gpu_targets_.contains(target_key(value))),
                         static_cast<unsigned long long>(last.first),
                         static_cast<unsigned long long>(last.second));
        }
        if (const auto gpu_source = gpu_targets_.find(target_key(value));
            gpu_source != gpu_targets_.end()) {
            if (ui_native_on_ && scan_target == 1) {
                gpu_->ui_census = &ui_;  // from the first scan copy on
                ui_native_scan(gpu_source->first, gpu_source->second);
            }
            auto& destination = scan_targets_[scan_target];
            // pmload NWIIU_RES_SCALE: the presented scan texture keeps the GPU
            // size of the target (2x), the guest-size scan buffer is separate.
            // hitches review: one pure sizing function (gx2_scan_convert.h)
            const ScanSyncSize scan_size = scan_sync_size(
                value.width, value.height, gpu_source->second.supersample(),
                present_up(scan_target, gpu_source->second.supersample()));
            const bool source_downscaled = gpu_source->second.down > 1;
            const uint32_t scan_up = scan_size.up;
            const uint32_t scan_w = scan_size.present_w;
            const uint32_t scan_h = scan_size.present_h;
            // pmfix3 NWIIU_SCAN_SRGB: the TV/DRC scan buffer is sRGB-typed
            // (GX2SetTVBuffer format 0x4xx); the copy from a linear colour
            // buffer encodes. Float sources are read back in their own format.
            ScanTransfer scan_xfer = ScanTransfer::none;
            if (scan_srgb_on()) {
                const auto& scan_state = scan_target == 4 ? state.drc_scan_buffer
                                                          : state.tv_scan_buffer;
                scan_xfer = scan_transfer(value.format, scan_state.format);
                if (scan_formats_logged_++ < 4) {
                    std::fprintf(stderr,
                                 "SCAN-FORMAT target=%u scan=%X source=%X xfer=%s\n",
                                 scan_target, scan_state.format, value.format,
                                 scan_xfer == ScanTransfer::encode ? "encode"
                                 : scan_xfer == ScanTransfer::decode ? "decode"
                                                                     : "none");
                }
            }
            if (scan_direct_) {
                const auto& t = gpu_source->second;
                // pmbest7: RGB10A2 (NWIIU_SCAN_DIRECT_RGB10) or R11G11B10F (NWIIU_SCAN_DIRECT_FLOAT / _R11)
                // sources are sRGB-encoded on the GPU into the presented texture (scan_async.h encode_packed).
                const DirectScan scan{scan_target, scan_w, scan_h, t.supersample(), scan_up,
                    t.format == HostFormat::rgba8 && value.format == 0x1Au &&
                        t.width == scan_w && t.height == scan_h,
                    scan_xfer != ScanTransfer::none,
                    gamepad_display_.layout() == GamePadLayout::popup,
                    movie_active() || movie_present_.has_value(),
                    NWII_CACHED_GETENV("NWIIU_FRAME_DUMP") != nullptr ||
                        NWII_CACHED_GETENV("NWIIU_DRC_DUMP") != nullptr,
                    !source_downscaled &&
                        DirectScan::encode_packed(value.format, t.format == HostFormat::rgb10a2,
                        t.format == HostFormat::r11g11b10f, t.width == scan_w && t.height == scan_h,
                        scan_xfer == ScanTransfer::encode, shader_async::enabled(),
                        scan_direct_rgb10_on_,
                        // pmbest7 NWIIU_SCAN_DIRECT_FLOAT = upstream NWIIU_SCAN_DIRECT_R11
                        scan_direct_float_on_ || prep_gate("NWIIU_SCAN_DIRECT_R11"))};
                if (direct_scan(destination, t, scan)) return;
                // pmbest7: say once per target why the GPU-direct scan copy was not taken (the
                // fallback is a GPU idle wait + readback + CPU encode/copy every frame).
                if (scan_direct_declines_logged_ < 4 && !(scan_direct_declined_mask_ & (1u << (scan_target & 7)))) {
                    scan_direct_declined_mask_ |= 1u << (scan_target & 7);
                    ++scan_direct_declines_logged_;
                    std::fprintf(stderr,
                                 "SCAN-DIRECT declined target=%u fmt=%X host=%u src=%ux%u scan=%ux%u scale=%u up=%u "
                                 "plain=%d xfer=%d encode_gpu=%d popup=%d movie=%d capture=%d\n",
                                 scan_target, value.format, unsigned(t.format), t.width, t.height, scan_w,
                                 scan_h, t.scale, scan_up, int(scan.plain_rgba8), int(scan.transfer),
                                 int(scan.encode_linear), int(scan.popup), int(scan.movie), int(scan.capture));
                }
            }
            if (destination.direct || destination.texture == nullptr ||
                destination.width != scan_w ||
                destination.height != scan_h ||
                !destination.static_texture) {
                if (scan_async_level_on() == 4) scan_async_drain();
                release_scan_texture(destination);
                destination.texture = create_scan_texture(
                    renderer_, static_cast<int>(scan_w), static_cast<int>(scan_h),
                    scan_streaming_enabled());
                destination.width = scan_w;
                destination.height = scan_h;
                destination.static_texture = true;
                if (destination.texture == nullptr ||
                    !SDL_SetTextureScaleMode(destination.texture,
                                             SDL_SCALEMODE_LINEAR) ||
                    !SDL_SetTextureBlendMode(destination.texture,
                                             SDL_BLENDMODE_NONE)) {
                    fail("SDL GPU scan target");
                }
            }
            // pm-mfx step 3 NWIIU_UPSCALE_GPU_INPUT: no readback at all; the
            // scaler reads the target on the shared SDL_GPU Metal device.
            if (SDL_Texture* zc = present_upscale_gpu(
                    gpu_source->second, scan_size.in_w, scan_size.in_h, scan_up, scan_xfer)) {
                destination.present = zc;
                destination.source_swap = swap_count_ + 1;
                // 1x-size placeholder (dumps read the ring surface back)
                destination.pixels.resize(static_cast<size_t>(scan_size.in_w) *
                                          scan_size.in_h * 4);
                return;
            }
            std::vector<uint8_t> pixels;
            const bool async_plain = scan_async_plain(
                scan_async_level_on(), scan_target, scan_xfer != ScanTransfer::none,
                WiiUGpu::is_rgba8_family(gpu_source->second.format));
            // A synchronous fallback on the shared device must stay in
            // step with direct scans, including transitions to a popup.
            if (!shared_renderer_ && (async_plain ||
                scan_async_eligible(
                    scan_async_level_on(), scan_target,
                    scan_xfer == ScanTransfer::encode,
                    WiiUGpu::is_rgba8_family(gpu_source->second.format)))) {
                const auto& t = gpu_source->second;
                // Resolve whatever the GPU has finished; block only when every
                // slot is still in flight.
                const auto start = scan_timing_ ? framecost::now_ns() : 0;
                const auto index = scan_async_acquire(
                    scan_ring_, scan_async_blocked_,
                    [&](std::size_t i) {
                        if (scan_async_level_on() == 4 && !scan_pair_.prior(scan_ring_.resolves()))
                            return false;
                        return gpu_->async_read_ready(scan_slots_[i].read);
                    },
                    [&](std::size_t i) { scan_async_resolve_slot(i); });
                auto& slot = scan_slots_[index];
                if (scan_timing_) scan_cost_.acquire_ns += framecost::now_ns() - start;
                {
                    CostScope cost(scan_timing_ ? &scan_cost_.submit_ns : nullptr);
                    slot.read = gpu_->begin_download_raw_async(t, !source_downscaled);
                }
                slot.source_swap = swap_count_ + 1;
                slot.format = t.format;
                slot.bytes_per_texel = WiiUGpu::texel_bytes(t.format);
                slot.scan_target = scan_target;
                slot.plain = async_plain;
                slot.width = t.width * t.supersample();
                slot.height = t.height * t.supersample();
                slot.up = scan_up;
                scan_ring_.submitted();
                if (scan_async_level_on() == 4) scan_pair_.submitted(scan_target);
                if (destination.pixels.empty()) {
                    scan_async_drain();  // nothing to show yet: first frame sync
                }
                return;
            }
            // Any synchronous writer must not be overtaken by older frames.
            scan_async_drain();
            if (scan_xfer == ScanTransfer::encode &&
                !WiiUGpu::is_rgba8_family(gpu_source->second.format)) {
                const auto& t = gpu_source->second;
                const auto raw = gpu_->download_raw(t, !source_downscaled);
                // hitches: the readback holds the target's texels (in_w x
                // in_h); scan_w x scan_h also carries the present factor.
                pixels = scan_sync_encode(t.format, WiiUGpu::texel_bytes(t.format), raw,
                                          scan_size);
            } else {
                pixels = gpu_->download(gpu_source->second, !source_downscaled);
                scan_convert_rgba8(scan_xfer, pixels.data(), pixels.size() / 4);
            }
            destination.present =
                present_upscale(scan_size.in_w, scan_size.in_h, scan_up, pixels);
            destination.pixels = pixels;
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
                scan_copies_ < 8) {
                uint8_t max_rgb = 0;
                size_t visible = 0;
                for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
                    const uint8_t rgb = std::max(
                        pixels[i], std::max(pixels[i + 1], pixels[i + 2]));
                    max_rgb = std::max(max_rgb, rgb);
                    visible += rgb != 0;
                }
                ++scan_copies_;
                std::fprintf(stderr,
                             "GPU-SCANCOPY image=%08X scan=%u rgb=%u visible=%zu\n",
                             value.image, scan_target, max_rgb, visible);
            }
            if (destination.present == nullptr &&
                !SDL_UpdateTexture(destination.texture, nullptr,
                                   pixels.data(),
                                   static_cast<int>(scan_w * 4))) {
                fail("SDL GPU scan download");
            }
            ++destination.revision;
            destination.source_swap = swap_count_ + 1;
            return;
        }
        for (const auto& [candidate_key, candidate] : gpu_targets_) {
            if (std::get<0>(candidate_key) != value.image ||
                std::get<3>(candidate_key) != value.format ||
                std::get<4>(candidate_key) != value.image_size ||
                std::get<5>(candidate_key) != value.mode ||
                std::get<6>(candidate_key) != value.swizzle ||
                std::get<7>(candidate_key) != value.pitch) {
                continue;
            }
            auto& destination = scan_targets_[scan_target];
            if (destination.direct || destination.texture == nullptr ||
                destination.width != std::get<1>(candidate_key) ||
                destination.height != std::get<2>(candidate_key) ||
                !destination.static_texture) {
                if (scan_async_level_on() == 4) scan_async_drain();
                release_scan_texture(destination);
                destination.texture = create_scan_texture(
                    renderer_, static_cast<int>(std::get<1>(candidate_key)), static_cast<int>(std::get<2>(candidate_key)),
                    scan_streaming_enabled());
                destination.width = std::get<1>(candidate_key);
                destination.height = std::get<2>(candidate_key);
                destination.static_texture = true;
                if (destination.texture == nullptr ||
                    !SDL_SetTextureScaleMode(destination.texture,
                                             SDL_SCALEMODE_LINEAR) ||
                    !SDL_SetTextureBlendMode(destination.texture,
                                             SDL_BLENDMODE_NONE)) {
                    fail("SDL GPU scan view");
                }
            }
            scan_async_drain();
            if (gpu_copy_on_) {
                flush_gpu_clear(candidate_key);
            }
            const auto pixels = gpu_->download(candidate);
            destination.pixels = pixels;
            destination.present = nullptr;
            if (!SDL_UpdateTexture(
                    destination.texture, nullptr, pixels.data(),
                    static_cast<int>(std::get<1>(candidate_key) * 4u))) {
                fail("SDL GPU scan view upload");
            }
            ++destination.revision;
            destination.source_swap = swap_count_ + 1;
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "GPU-SCANCOPY-ALIAS image=%08X source=%ux%u scan=%ux%u allocated=%ux%u bytes=%zu scan=%u\n",
                             value.image, std::get<1>(candidate_key),
                             std::get<2>(candidate_key), value.width,
                             value.height, destination.width,
                             destination.height, destination.pixels.size(),
                             scan_target);
                if (scan_target == 1 && scan_probe_logs_ < 8) {
                    uint8_t max_rgb = 0;
                    size_t visible = 0;
                    for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
                        const uint8_t rgb = std::max(
                            pixels[i], std::max(pixels[i + 1], pixels[i + 2]));
                        max_rgb = std::max(max_rgb, rgb);
                        visible += rgb != 0;
                    }
                    ++scan_probe_logs_;
                    std::fprintf(stderr,
                                 "SCANALIAS-PROBE copy#%llu src_rgb=%u "
                                 "src_visible=%zu src_first=%u,%u,%u,%u "
                                 "uploaded=1\n",
                                 static_cast<unsigned long long>(
                                     state.scan_copy_count),
                                 max_rgb, visible, pixels[0], pixels[1],
                                 pixels[2], pixels[3]);
                }
            }
            return;
        }
        scan_async_drain();
        const auto source = targets_.find(target_key(value));
        if (source == targets_.end()) {
            if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "SCANMISS image=%08X %ux%u fmt=%08X scan=%u "
                             "targets=%zu\n",
                             value.image, value.width, value.height,
                             value.format, scan_target, targets_.size());
            }
            return;
        }
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr &&
            (scan_copies_ < 40 || state.scan_copy_count % 500 == 0)) {
            ++scan_copies_;
            std::fprintf(stderr,
                         "SCANCOPY image=%08X %ux%u -> scan=%u tex=%p\n",
                         value.image, value.width, value.height, scan_target,
                         static_cast<void*>(source->second.texture));
        }
        auto& destination = scan_targets_[scan_target];
        if (destination.direct || destination.texture == nullptr ||
            destination.width != source->second.width ||
            destination.height != source->second.height ||
            destination.static_texture) {
            release_scan_texture(destination);
            destination.texture = SDL_CreateTexture(
                renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                static_cast<int>(source->second.width),
                static_cast<int>(source->second.height));
            destination.width = source->second.width;
            destination.height = source->second.height;
            destination.static_texture = false;
            destination.pixels.clear();
            if (destination.texture == nullptr ||
                !SDL_SetTextureScaleMode(destination.texture,
                                         SDL_SCALEMODE_LINEAR)) {
                fail("SDL GX2 scan target");
            }
        }
        destination.present = nullptr;
        if (!SDL_SetTextureBlendMode(source->second.texture,
                                     SDL_BLENDMODE_NONE) ||
            !SDL_SetRenderTarget(renderer_, destination.texture) ||
            !SDL_RenderTexture(renderer_, source->second.texture, nullptr,
                               nullptr) ||
            !SDL_SetTextureBlendMode(source->second.texture,
                                     SDL_BLENDMODE_BLEND)) {
            fail("SDL GX2 scan copy");
        }
        ++destination.revision;
        destination.source_swap = swap_count_ + 1;
        if (NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr && scan_target == 1 &&
            (scan_probe_logs_ < 8 || state.scan_copy_count % 500 == 0)) {
            ++scan_probe_logs_;
            const SDL_Rect probe{
                static_cast<int>(destination.width / 2),
                static_cast<int>(destination.height / 2), 1, 1};
            SDL_SetRenderTarget(renderer_, destination.texture);
            uint32_t dst_px = 0;
            if (SDL_Surface* shot = SDL_RenderReadPixels(renderer_, &probe);
                shot != nullptr) {
                dst_px = *static_cast<const uint32_t*>(shot->pixels);
                SDL_DestroySurface(shot);
            }
            SDL_SetRenderTarget(renderer_, source->second.texture);
            uint32_t src_px = 0;
            if (SDL_Surface* shot = SDL_RenderReadPixels(renderer_, &probe);
                shot != nullptr) {
                src_px = *static_cast<const uint32_t*>(shot->pixels);
                SDL_DestroySurface(shot);
            }
            std::fprintf(stderr, "SCANPROBE scancopy#%llu src=%08X dst=%08X\n",
                         static_cast<unsigned long long>(state.scan_copy_count), src_px,
                         dst_px);
        }
    }

    // ---- native movie path, direct tier (NWIIU_NATIVE_MOVIE=2) ----
    bool movie_active() const {
        return native_movie::direct_enabled() && native_movie::store().active();
    }

    // True when the draw must not execute (direct presentation covers it).
    bool movie_on_draw(const Gx2State& state) {
        if (!state.color_buffers[0].valid) {
            return false;
        }
        native_movie::DrawInfo info;
        const auto target_surface = color_surface(state.color_buffers[0].args[0]);
        info.target_image = target_surface.image;
        movie_sampled_.clear();
        try {
            const auto* translated_ptr = cached_shader_or_null(state);
            if (translated_ptr == nullptr) {
                return false;  // NWIIU_SHADER_ASYNC: translating; gpu_draw skips
            }
            const auto& translated = *translated_ptr;
            for (const uint32_t slot : translated.ps_sampler_slots) {
                if (slot >= state.pixel_texture_addresses.size() ||
                    state.pixel_texture_addresses[slot] == 0) {
                    continue;
                }
                const auto value = pixel_surface(state, slot);
                if (value.image == 0) {
                    continue;
                }
                if (const auto tag = movie_tag(value)) {
                    info.movie_serial = tag->serial;
                } else {
                    movie_sampled_.push_back(value.image);
                }
            }
        } catch (const std::exception&) {
            // Unknown shader: classified by its target only.
        }
        info.sampled_images = movie_sampled_;
        const bool blend = ((state.cb_color_control >> 8) & 1u) != 0;
        const float view_w = std::fabs(as_float(state.viewport.args[2]));
        const float view_h = std::fabs(as_float(state.viewport.args[3]));
        info.opaque_fullscreen =
            !blend && state.last_draw.count <= 6 &&
            (!state.viewport.valid ||
             (view_w + 1.0f >= static_cast<float>(target_surface.width) &&
              view_h + 1.0f >= static_cast<float>(target_surface.height)));
        const auto action = movie_cls_.on_draw(info);
        if (NWII_CACHED_GETENV("NWIIU_NATIVE_MOVIE_TRACE") != nullptr &&
            (info.movie_serial.has_value() || movie_trace_logs_ < 400) &&
            movie_trace_logs_++ < 2000) {
            std::fprintf(
                stderr,
                "NATIVE-MOVIE draw#%llu swap=%llu target=%08X %ux%u serial=%d "
                "sampled=%zu blend=%d count=%u vp=%d %gx%g full=%d direct=%d "
                "action=%s\n",
                static_cast<unsigned long long>(state.draw_count),
                static_cast<unsigned long long>(swap_count_),
                info.target_image, target_surface.width, target_surface.height,
                info.movie_serial.has_value()
                    ? static_cast<int>(*info.movie_serial) : -1,
                movie_sampled_.size(), blend ? 1 : 0, state.last_draw.count,
                state.viewport.valid ? 1 : 0, view_w, view_h,
                info.opaque_fullscreen ? 1 : 0, movie_cls_.direct() ? 1 : 0,
                action == native_movie::Action::skip ? "skip" : "execute");
        }
        if (action == native_movie::Action::skip) {
            ++movie_skipped_;
            return true;
        }
        return false;
    }

    // True when the scan copy is replaced by direct presentation.
    bool movie_on_scan(const Gx2State& state) {
        const uint32_t descriptor = state.last_scan_copy.args[0];
        if (descriptor == 0) {
            return false;
        }
        const auto serial =
            movie_cls_.on_scan_copy(surface(descriptor).image);
        if (!serial.has_value()) {
            return false;
        }
        if (state.last_scan_copy.args[1] == 1) {
            movie_present_ = serial;
        }
        return true;
    }

    // NWIIU_NATIVE_MOVIE_MATRIX=bt601_full|bt601|bt709 (default bt709) and
    // NWIIU_NATIVE_MOVIE_GAMMA (default 1; Color Splash's movie shader ends
    // in pow(x, 2.2), so its profile uses 2.2 to match the game picture).
    static native_movie::ConvertParams movie_params() {
        const char* matrix = NWII_CACHED_GETENV("NWIIU_NATIVE_MOVIE_MATRIX");
        const char* gamma = NWII_CACHED_GETENV("NWIIU_NATIVE_MOVIE_GAMMA");
        // pmfix3: with NWIIU_SCAN_SRGB the game's pow(x, 2.2) movie output is
        // the linear value the scan-out encode turns back into the video
        // value, so the direct present must not apply the power itself.
        return native_movie::params_for(
            matrix == nullptr ? "" : matrix,
            gamma == nullptr || scan_srgb_on()
                ? 1.0f
                : std::max(0.1f, std::strtof(gamma, nullptr)));
    }

    bool movie_present(uint32_t serial) {
        auto frame = native_movie::store().find(serial);
        if (frame == nullptr) {
            frame = movie_last_;
        }
        if (frame == nullptr) {
            return false;
        }
        if (movie_texture_ == nullptr || movie_width_ != frame->width ||
            movie_height_ != frame->height) {
            SDL_DestroyTexture(movie_texture_);
            const SDL_PropertiesID props = SDL_CreateProperties();
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,
                                  SDL_PIXELFORMAT_RGBA32);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER,
                                  SDL_TEXTUREACCESS_STREAMING);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER,
                                  frame->width);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER,
                                  frame->height);
            movie_texture_ = SDL_CreateTextureWithProperties(renderer_, props);
            SDL_DestroyProperties(props);
            if (movie_texture_ == nullptr ||
                !SDL_SetTextureScaleMode(movie_texture_,
                                         SDL_SCALEMODE_LINEAR) ||
                !SDL_SetTextureBlendMode(movie_texture_, SDL_BLENDMODE_NONE)) {
                fail("SDL native movie texture");
            }
            movie_width_ = frame->width;
            movie_height_ = frame->height;
            movie_nv12_serial_ = 0;
        }
        if (movie_nv12_serial_ != frame->serial) {
            native_movie::nv12_to_rgba(*frame, movie_params(), movie_rgba_);
            if (!SDL_UpdateTexture(movie_texture_, nullptr, movie_rgba_.data(),
                                   static_cast<int>(frame->width * 4))) {
                fail("SDL native movie upload");
            }
            movie_nv12_serial_ = frame->serial;
        }
        movie_last_ = frame;
        if (const char* dir = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP")) {
            const char* text = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP_INTERVAL");
            const uint64_t interval = text == nullptr
                ? uint64_t{64}
                : std::max<uint64_t>(1, std::strtoull(text, nullptr, 10));
            // pmspike: the movie path honours NWIIU_FRAME_DUMP_FROM/_TO like the
            // scan path (INTV=1 with a window dumped every movie frame and
            // filled b2's disk on 2026-11-29).
            if (swap_count_ % interval == 0 && frame_dump_window_open(swap_count_)) {
                std::filesystem::create_directories(dir);
                SDL_Texture* shot_target = SDL_CreateTexture(
                    renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                    static_cast<int>(frame->width),
                    static_cast<int>(frame->height));
                if (shot_target != nullptr &&
                    SDL_SetRenderTarget(renderer_, shot_target) &&
                    SDL_RenderTexture(renderer_, movie_texture_, nullptr,
                                      nullptr)) {
                    if (SDL_Surface* shot =
                            SDL_RenderReadPixels(renderer_, nullptr)) {
                        const auto path =
                            std::filesystem::path(dir) /
                            ("frame_" + std::to_string(swap_count_) + ".bmp");
                        present_geometry::save_scan_bmp(
                            shot,
                            present_geometry::frame_dump_keep_alpha(
                                NWII_CACHED_GETENV("NWIIU_FRAME_DUMP_ALPHA")),
                            path.string().c_str());
                        SDL_DestroySurface(shot);
                    }
                }
                SDL_SetRenderTarget(renderer_, nullptr);
                SDL_DestroyTexture(shot_target);
                std::fprintf(stderr,
                             "FRAME swap=%llu native-movie serial=%u\n",
                             static_cast<unsigned long long>(swap_count_),
                             frame->serial);
            }
        }
        gamepad_display_.clear_touch_area();
        if (!present_geometry::window_presentable(SDL_GetWindowFlags(window_))) {
            return true;
        }
        int output_width = 0;
        int output_height = 0;
        if (!SDL_GetRenderOutputSize(renderer_, &output_width,
                                     &output_height)) {
            fail("SDL_GetRenderOutputSize");
        }
        const SDL_FRect destination = present_geometry::tv(output_width, output_height);
        if (!begin_window_frame(output_width, output_height) ||
            !SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255) ||
            !SDL_RenderClear(renderer_) ||
            !SDL_RenderTexture(renderer_, movie_texture_, nullptr,
                               &destination) ||
            !draw_audio_button() ||
            !SDL_RenderPresent(renderer_)) {
            fail("SDL native movie present");
        }
        if (++movie_presents_ % 300 == 1) {
            std::fprintf(stderr,
                         "NATIVE-MOVIE presents=%llu skipped-draws=%llu "
                         "swap=%llu serial=%u\n",
                         static_cast<unsigned long long>(movie_presents_),
                         static_cast<unsigned long long>(movie_skipped_),
                         static_cast<unsigned long long>(swap_count_),
                         frame->serial);
        }
        return true;
    }

    // Called once per swap: retire the store after a long time with no tagged
    // texture and no open decoder session (frees ~50 MB, no stale frames).
    void movie_swap_housekeeping() {
        if (!native_movie::enabled() || !native_movie::store().active()) {
            return;
        }
        if (movie_tag_seen_) {
            movie_tag_seen_ = false;
            movie_idle_swaps_ = 0;
            return;
        }
        if (++movie_idle_swaps_ >= 120 &&
            !native_movie::store().session_open()) {
            native_movie::store().retire();
            movie_last_.reset();
            movie_tex_serials_.clear();
            movie_idle_swaps_ = 0;
            std::fprintf(stderr, "NATIVE-MOVIE store retired swap=%llu\n",
                         static_cast<unsigned long long>(swap_count_));
        }
    }

    void swap(const Gx2State& state) {
        target_dump_flush();  // pmfix: last group of the dumped swap
        if (swap_log_on()) {  // pmfix3 NWIIU_SWAP_LOG=1: draws per swap
            std::fprintf(stderr, "SWAPLOG swap=%llu draws=%llu\n",
                         static_cast<unsigned long long>(swap_count_),
                         static_cast<unsigned long long>(state.draw_count - swap_base_draw_));
        }
        ++swap_count_;
        guest_swaps_pub_.store(swap_count_, std::memory_order_relaxed);  // best5: readable from other threads
        loadblock::guest_swap_count().store(swap_count_, std::memory_order_relaxed);  // best5d: load boost
        event_pump_.presented();
        spike_step();  // yoshismooth NWIIU_SPIKE_LOG
        swap_base_draw_ = state.draw_count;
        if (pkt_mode_ != drawpkt::Mode::off) {
            drawpkt::publish_bench(pkt_stats_);  // nxpktcache: bench row hit rates
            if (swap_count_ % 300 == 0) pkt_report();  // nxdrawpkt
        }
        if (swap_count_ % 300 == 0 && shcache::ShaderCache::instance() != nullptr) disk_memo_report();  // nxshcache
        if (rarena_on_ && swap_count_ % 300 == 0) rarena_report();  // nxdrawalloc
        if (swap_count_ % 300 == 0) scanneon::report(swap_count_);  // nxcapdiet NWIIU_NX_SCAN_NEON
        cull_swap();  // nxcull
        live_watch_.poll(livew::Dom::render, [this] { live_apply(); });  // nxlive49: one relaxed load per swap
        if (swap_count_ % 300 == 0 && rbound::mode() != rbound::Mode::Off) {  // nxrendergrow
            const auto& c = stream_cache_.stats();
            std::fprintf(stderr,
                         "nxrbound-r: swap=%llu mode=%s dyn=%zu dyn_rot=%llu dyn_disagree=%llu dyn_unsafe=%llu "
                         "stale_counts=%zu stale_resets=%llu prep_entries=%zu stream_entries=%zu\n",
                         static_cast<unsigned long long>(swap_count_), rbound::name(rbound::mode()),
                         stream_cache_.dynamic_size(),
                         static_cast<unsigned long long>(stream_cache_.dynamic_rotations()),
                         static_cast<unsigned long long>(c.dyn_disagree),
                         static_cast<unsigned long long>(c.dyn_unsafe), prep_stale_counts_.size(),
                         static_cast<unsigned long long>(rbound_stale_resets_), prep_draw_.size(),
                         stream_cache_.size());
        }
        if (swap_count_ % 300 == 0) {  // nxfastmalloc: "fmalloc:" line (NX, word on)
            if (alloclines::LineFn fn = alloclines::line()) std::fputs(fn(swap_count_).c_str(), stderr);
            if (alloclines::LineFn fn = alloclines::census_line()) std::fputs(fn(swap_count_).c_str(), stderr);  // nxcensus2
        }
        if (swap_count_ % progress::kLiveCountSwaps == 0) {  // csshaderlist S0
            framelog::print("%s\n",
                         progress::live_count_line(progress::read(), swap_count_,
                                                   "periodic").c_str());
            inline_why_report();
            if (content_first_on()) {  // wwhdperf
                std::fprintf(stderr,
                             "SHADER-CONTENT-FIRST swap=%llu shared=%llu addr_keys=%zu contents=%zu\n",
                             static_cast<unsigned long long>(swap_count_),
                             static_cast<unsigned long long>(content_first_shared_),
                             shader_translations_.size(), shader_content_memo_.size());
            }
        }
        if (prep_draw_mode_ != prepdraw::Mode::Off) {  // pm-prepdraw stage 0/1
            if (prep_draw_mode_ == prepdraw::Mode::Profile) {
                prep_draw_.end_swap(swap_count_);
            } else {
                prep_draw_.end_budgeted_swap(swap_count_, prep_draw_bytes_, prep_draw_budget_,
                    [](const PrepRecord& r) { return r.bytes; });
            }
            if (swap_count_ % 150 == 0) {
                framelog::print("%s\n",
                             prepdraw::stats_line(swap_count_, prep_draw_.stats(),
                                                  prep_draw_.size()).c_str());
                prep_draw_.stats() = {};
                if (index_memo_mode_ != prepdraw::MemoMode::Off) {
                    auto& ms = index_memo_.stats();
                    framelog::print("PREP-INDEX-MEMO swap=%llu mode=%s hits=%llu misses=%llu drops=%llu "
                                    "verified=%llu mismatched=%llu entries=%zu\n",
                                    static_cast<unsigned long long>(swap_count_),
                                    index_memo_mode_ == prepdraw::MemoMode::Verify ? "verify" : "1",
                                    (unsigned long long)ms.hits, (unsigned long long)ms.misses,
                                    (unsigned long long)ms.drops, (unsigned long long)ms.verified,
                                    (unsigned long long)ms.mismatched, index_memo_.size());
                    ms = {};
                }
            }
        }
        if (dx_used_on_ && swap_count_ % 300 == 0) {  // nxdrawdirect
            const auto& d = dx_stats_;
            framelog::print("nxdrawdirect: swap=%llu images=%llu used_words_avg=%.1f bank_kb_saved/f=%.1f whole_pct=%.1f "
                            "memo_hits=%llu memo_misses=%llu\n",
                            static_cast<unsigned long long>(swap_count_), (unsigned long long)d.images,
                            d.images ? double(d.used_words) / double(d.images) : 0.0,
                            double(d.bank_words - d.used_words) * 4.0 / 1024.0 / 300.0,
                            d.images ? 100.0 * double(d.whole) / double(d.images) : 0.0,
                            (unsigned long long)dx_memo_.hits, (unsigned long long)dx_memo_.misses);
            dx_stats_ = {};
        }
        if (regspan_mode_ != regspan::Mode::Off && swap_count_ % 300 == 0 && gpu_) {
            const auto [checked, bad] = gpu_->take_regspan_checks();
            regspan_census_.checked += checked;
            regspan_census_.bad += bad;
            char line[320];
            regspan_census_.line(line, sizeof line, swap_count_, regspan_mode_, 300.0);
            framelog::print("%s\n", line);
            regspan_census_ = {};
        }
        if (swap_count_ % 150 == 0 && unirange::stats_on()) {
            auto& c = unirange::counters();
            const uint64_t n = c.pushes.exchange(0), img = c.image_bytes.exchange(0), hole = c.hole_bytes.exchange(0),
                           rp = c.range_pushes.exchange(0);
            framelog::print("UNIFORM-RANGE swap=%llu pushes=%llu range_pushes=%llu image_B/push=%llu read_B/push=%llu\n",
                            static_cast<unsigned long long>(swap_count_), (unsigned long long)n, (unsigned long long)rp,
                            (unsigned long long)(n ? img / n : 0), (unsigned long long)(n ? (img - hole) / n : 0));
        }
        if (swap_count_ % 150 == 0 && uniform_direct_mode_ != unidirect::Mode::Off && gpu_) {
            const auto u = gpu_->uniform_direct_stats();
            framelog::print("UNIFORM-DIRECT swap=%llu mode=%s stage_dedup=%llu push_skipped=%llu "
                            "verify_draws=%llu verify_bad=%llu inplace=%d adopted=%llu copied=%llu "
                            "over_budget=%llu pool_kb=%zu\n",
                            static_cast<unsigned long long>(swap_count_),
                            uniform_direct_mode_ == unidirect::Mode::Verify ? "verify" : "1",
                            (unsigned long long)u.dedup, (unsigned long long)u.skipped,
                            (unsigned long long)uni_verify_draws_, (unsigned long long)uni_verify_bad_,
                            gpu_->uniform_inplace() ? 1 : 0, (unsigned long long)u.pool.adopted,
                            (unsigned long long)u.pool.refused, (unsigned long long)u.pool.over_budget,
                            u.pool_kb);
            uni_verify_draws_ = uni_verify_bad_ = 0;
        }
        flightrec::note_swap(state.draw_count);
        // Group both readbacks, but never display mismatched swaps. Resolve
        // before any presentation path, including a movie taking over.
        if (scan_async_level_on() == 3) scan_async_drain();
        if (scan_async_level_on() == 4) {
            if (movie_present_) scan_pair_.synchronize();
            const auto hold = scan_pair_.finish(scan_ring_.submits(), scan_ring_.in_flight());
            while (scan_ring_.in_flight() > hold) scan_async_resolve_oldest(true);
        }
        if (native_movie::enabled()) {
            movie_swap_housekeeping();
            const auto serial = std::exchange(movie_present_, std::nullopt);
            movie_cls_.on_swap();
            if (serial.has_value() && movie_present(*serial)) {
                return;
            }
        }
        if (NWII_CACHED_GETENV("NWIIU_FRAG_DUMP") != nullptr && dbg_ub_addr_ != 0 &&
            swap_count_ % 20 == 0) {
            std::fprintf(stderr, "UB-AT-SWAP swap=%llu addr=%08X:", 
                         static_cast<unsigned long long>(swap_count_), dbg_ub_addr_);
            for (uint32_t i = 0; i < 12; ++i)
                std::fprintf(stderr, " %g", std::bit_cast<float>(mem_.read32(dbg_ub_addr_ + i * 4, 0)));
            std::fputc('\n', stderr);
        }
        auto& source = scan_targets_[1];
        auto& drc = scan_targets_[4];
        // A popup can open between the last copy and this swap. It owns
        // another renderer and can only use the most recent CPU pixels.
        if (drc.direct && drc.pixels.empty() && gamepad_display_.layout() == GamePadLayout::popup) {
            drc.pixels = gpu_->download({drc.direct, drc.width, drc.height, HostFormat::rgba8});
        }
        static const uint64_t dump_interval = [] {
            const char* value = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP_INTERVAL");
            return value == nullptr
                       ? uint64_t{64}
                       : std::max(uint64_t{1}, static_cast<uint64_t>(
                                                       std::strtoull(
                                                           value, nullptr, 10)));
        }();
        if (const char* dir = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP");
            dir != nullptr && swap_count_ % dump_interval == 0 &&
            frame_dump_window_open(swap_count_)) {
            scan_async_drain();  // dumps always show the current swap's frame
            if (source.present != nullptr && mfx_zc_slot_ >= 0) {
                mfx_.read_surface(static_cast<uint32_t>(mfx_zc_slot_), source.pixels);
            }
            std::filesystem::create_directories(dir);
            std::fprintf(stderr,
                         "FRAME swap=%llu scan1=%p %ux%u bytes=%zu draw_count=%llu "
                         "scan_copy_count=%llu flush_count=%u "
                         "vsync_wait_count=%llu\n",
                         static_cast<unsigned long long>(swap_count_),
                         static_cast<void*>(source.texture), source.width,
                         source.height, source.pixels.size(),
                         static_cast<unsigned long long>(state.draw_count),
                         static_cast<unsigned long long>(
                             state.scan_copy_count),
                         state.flush_count,
                         static_cast<unsigned long long>(
                             state.vsync_wait_count));
            auto dump_texture = [&](Target& target,
                                    const std::string& name) {
                if (target.texture == nullptr) {
                    return;
                }
                SDL_Surface* shot = nullptr;
                uint32_t crop_k = 1;
                for (const auto& t : res_cfg_.targets) {
                    if (res_cfg_.on() && target.width == t.w * res_cfg_.scale &&
                        target.height == t.h * res_cfg_.scale) {
                        crop_k = res_cfg_.scale;
                    }
                }
                const auto crop = frame_dump_crop(target.width, target.height, crop_k);
                if (name == "frame" && crop.valid && target.static_texture &&
                    !target.pixels.empty()) {
                    // pmflick NWIIU_FRAME_DUMP_CROP=x,y,w,h: dump only a sub-rectangle.
                    shot = SDL_CreateSurfaceFrom(
                        static_cast<int>(crop.w), static_cast<int>(crop.h),
                        SDL_PIXELFORMAT_RGBA32,
                        target.pixels.data() +
                            (static_cast<size_t>(crop.y) * target.width + crop.x) * 4,
                        static_cast<int>(target.width * 4));
                } else if (target.static_texture && !target.pixels.empty()) {
                    shot = SDL_CreateSurfaceFrom(
                        static_cast<int>(target.width),
                        static_cast<int>(target.height),
                        SDL_PIXELFORMAT_RGBA32, target.pixels.data(),
                        static_cast<int>(target.width * 4));
                } else if (SDL_SetRenderTarget(renderer_, target.texture)) {
                    shot = SDL_RenderReadPixels(renderer_, nullptr);
                }
                if (shot != nullptr) {
                    const auto path =
                        std::filesystem::path(dir) /
                        (name + "_" + std::to_string(swap_count_) + ".bmp");
                    static const bool keep_alpha = present_geometry::frame_dump_keep_alpha(
                        NWII_CACHED_GETENV("NWIIU_FRAME_DUMP_ALPHA"));
                    present_geometry::save_scan_bmp(shot, keep_alpha, path.string().c_str());
                    SDL_DestroySurface(shot);
                }
            };
            dump_texture(source, "frame");
            if (NWII_CACHED_GETENV("NWIIU_DRC_DUMP") != nullptr) {
                // wwhd3: GamePad (scan target 4) frame next to the TV frame.
                dump_texture(scan_targets_[4], "drc");
            }
            if (swap_count_ == 128) {
                size_t index = 0;
                for (auto& [key, target] : targets_) {
                    char name[64];
                    std::snprintf(name, sizeof(name), "target%zu_%08X_%ux%u",
                                  index++, std::get<0>(key), target.width,
                                  target.height);
                    dump_texture(target, name);
                }
            }
        }
        const loadscreen::View load_view = load_overlay_step();
        if (source.texture == nullptr && !load_view.show) {
            return;
        }
        // yoshiseam NWIIU_PRESENT_HOLD: a swap whose draws were skipped for pending shader builds
        // keeps the last complete frame on screen (the load card, when on, takes precedence).
        // yoshiload: the window follows the game's content opens (FS HLE) and the card.
        if (load_block_.config().enabled) {
            const uint64_t opens = loadblock::open_feed().distinct();
            loadblock::Evidence ev;
            ev.now_ms = progress::now_ms();
            ev.opens = opens - load_block_opens_base_;
            ev.card = load_view.show;
            load_block_opens_base_ = opens;
            load_block_.step(ev);
            if (load_block_.active() != load_block_logged_active_) {
                load_block_logged_active_ = load_block_.active();
                loadblock::episode_open_flag().store(load_block_logged_active_, std::memory_order_relaxed);
                std::fprintf(stderr,
                             "LOAD-BLOCK %s reason=%s swap=%llu episodes=%llu expired=%llu "
                             "episode_opens=%llu opens_total=%llu inline_builds=%llu async_sent=%llu\n",
                             load_block_logged_active_ ? "open" : "closed",
                             loadblock::reason_name(load_block_logged_active_
                                                        ? load_block_.open_reason()
                                                        : load_block_.close_reason()),
                             static_cast<unsigned long long>(swap_count_),
                             static_cast<unsigned long long>(load_block_.episodes()),
                             static_cast<unsigned long long>(load_block_.expired()),
                             static_cast<unsigned long long>(load_block_.episode_opens()),
                             static_cast<unsigned long long>(opens),
                             static_cast<unsigned long long>(load_block_inline_),
                             static_cast<unsigned long long>(load_block_async_));
            }
        }
        if (present_hold_step(load_view.show)) {
            return;
        }
        const char* dump_dir = present_dump_directory();
        // Skip the backbuffer work before SDL can wait on an occluded Metal
        // drawable. Keep guest rendering, audio, and a visible GamePad running.
        if (dump_dir == nullptr &&
            !present_geometry::window_presentable(SDL_GetWindowFlags(window_))) {
            if (gamepad_display_.layout() == GamePadLayout::corner) {
                gamepad_display_.clear_touch_area();
            }
            gamepad_display_.present_popup(drc.texture, drc.width, drc.height,
                                           drc.pixels, drc.revision);
            return;
        }
        int output_width = 0;
        int output_height = 0;
        if (!SDL_GetRenderOutputSize(renderer_, &output_width,
                                     &output_height)) {
            fail("SDL_GetRenderOutputSize");
        }
        const SDL_FRect destination = present_geometry::tv(output_width, output_height);
        // pmload: while the frame is not a valid game picture the loading card
        // replaces it (cross-fades back over load_view.alpha).
        if (!begin_window_frame(output_width, output_height) ||
            !SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255) ||
            !SDL_RenderClear(renderer_) ||
            (source.texture != nullptr && !(load_view.show && load_view.alpha >= 1.0f) &&
             !SDL_RenderTexture(renderer_,
                                source.present != nullptr ? source.present : source.texture,
                                nullptr, &destination)) ||
            !gamepad_display_.draw_corner(drc.texture, drc.width, drc.height, destination,
                                         output_width, output_height)) {
            fail("SDL GX2 present");
        }
        if (load_view.show) {
            draw_load_card(load_view);
        } else {
            loadblock::card_in_frame_flag().store(false, std::memory_order_relaxed);  // a plain game picture
            loadblock::runtime_card_ms().store(0, std::memory_order_relaxed);
        }
        if (!draw_progress_overlay()) {
            fail("SDL GX2 present");
        }
        if (!draw_audio_button()) fail("SDL audio button");
        if (dump_dir != nullptr) present_dump(dump_dir);
        {
            CostScope cost(scan_timing_ ? &scan_cost_.present_ns : nullptr);
            if (!SDL_RenderPresent(renderer_)) {
                fail("SDL GX2 present");
            }
        }
        present_hold_shown_ = true;
        gamepad_display_.present_popup(drc.texture, drc.width, drc.height,
                                       drc.pixels, drc.revision);
    }

    // pmload NWIIU_PRESENT_DUMP=dir: the composited window frame (what the user
    // sees: scaled game frame + loading card / compile card) as
    // present_<swap>.bmp, every NWIIU_FRAME_DUMP_INTERVAL swaps inside the
    // NWIIU_FRAME_DUMP_FROM/_TO window. Optional NWIIU_PRESENT_DUMP_CROP=x,y,w,h
    // in window pixels.
    const char* present_dump_directory() const {
        const char* dir = NWII_CACHED_GETENV("NWIIU_PRESENT_DUMP");
        if (dir == nullptr) {
            return nullptr;
        }
        static const uint64_t interval = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_FRAME_DUMP_INTERVAL");
            return v == nullptr ? uint64_t{64}
                                : std::max(uint64_t{1}, static_cast<uint64_t>(
                                                            std::strtoull(v, nullptr, 10)));
        }();
        return swap_count_ % interval == 0 && frame_dump_window_open(swap_count_) ? dir : nullptr;
    }

    void present_dump(const char* dir) {
        std::filesystem::create_directories(dir);
        SDL_Rect crop{};
        unsigned x = 0, y = 0, w = 0, h = 0;
        const char* c = NWII_CACHED_GETENV("NWIIU_PRESENT_DUMP_CROP");
        const bool has_crop =
            c != nullptr && std::sscanf(c, "%u,%u,%u,%u", &x, &y, &w, &h) == 4 && w > 0 && h > 0;
        if (has_crop) {
            crop = {static_cast<int>(x), static_cast<int>(y), static_cast<int>(w),
                    static_cast<int>(h)};
        }
        SDL_Surface* shot =
            SDL_RenderReadPixels(renderer_, has_crop ? &crop : nullptr);
        if (shot != nullptr) {
            const auto path = std::filesystem::path(dir) /
                              ("present_" + std::to_string(swap_count_) + ".bmp");
            if (!present_geometry::save_present_bmp(shot, SDL_GetWindowFlags(window_),
                                                     path.string().c_str())) {
                std::fprintf(stderr, "PRESENT-DUMP failed: %s\n", SDL_GetError());
            }
            SDL_DestroySurface(shot);
        }
    }

    // pmload NWIIU_LOAD_OVERLAY=1: per-swap evidence -> loadscreen::Detector.
    loadscreen::View load_overlay_step() {
        if (!load_det_.config().enabled) {
            return {};
        }
        loadscreen::SwapEvidence e;
        e.now_ms = progress::now_ms();
        e.fallback_draws = std::exchange(load_fallback_draws_, 0u);
        e.tv_scan_copied = std::exchange(load_tv_copied_, false);
        e.draws = std::exchange(load_draws_, 0u);
        const bool boot_was_open = load_det_.boot_open();
        {
            const uint64_t unpatched =
                loadscreen::unpatched_binds().load(std::memory_order_relaxed);
            e.unpatched_binds = static_cast<uint32_t>(
                std::min<uint64_t>(unpatched - load_unpatched_base_, 1u << 30));
            load_unpatched_base_ = unpatched;
        }
        if (shader_async::enabled()) {
            const uint64_t skipped = shader_async::queue().stats().skipped_draws;
            e.skipped_draws = static_cast<uint32_t>(
                std::min<uint64_t>(skipped - load_async_skipped_base_, 1u << 30));
            load_async_skipped_base_ = skipped;
        }
        const auto view = load_det_.step(e);
        if (view.show && view.alpha >= 1.0f && view.swaps_hidden == 1) {
            std::fprintf(stderr,
                         "LOAD-OVERLAY on swap=%llu reason=%s fallback_draws=%u "
                         "skipped=%u tv_copy=%d\n",
                         static_cast<unsigned long long>(swap_count_),
                         loadscreen::reason_name(view.reason), e.fallback_draws,
                         e.skipped_draws, e.tv_scan_copied ? 1 : 0);
        } else if (load_was_shown_ && !view.show) {
            std::fprintf(stderr, "LOAD-OVERLAY off swap=%llu episodes=%llu covered=%llu\n",
                         static_cast<unsigned long long>(swap_count_),
                         static_cast<unsigned long long>(load_det_.episodes()),
                         static_cast<unsigned long long>(load_det_.covered_swaps()));
        }
        load_was_shown_ = view.show;
        if (boot_was_open && !load_det_.boot_open()) {
            std::fprintf(stderr, "BOOT-CARD first picture swap=%llu draws=%u card_ms=%llu idle_redraws=%llu\n",
                         static_cast<unsigned long long>(swap_count_), e.draws,
                         static_cast<unsigned long long>(load_boot_since_ms_ != 0 ? e.now_ms - load_boot_since_ms_ : 0),
                         static_cast<unsigned long long>(load_boot_idle_frames_));
        }
        if (view.show) load_last_present_ms_ = e.now_ms;
        return view;
    }

    // nxslow NWIIU_BOOT_CARD: while the boot gate waits for the first real picture and no swap came for
    // boot_idle_ms, redraw the card from the render thread (a blocking load with no swaps must not look
    // like a frozen screen). Returns the service timeout, capped so the next redraw is on time.
    int service_boot_card(int timeout_us) {
        if (!load_det_.boot_open()) return timeout_us;
        const uint64_t now = progress::now_ms();
        if (load_boot_since_ms_ == 0) load_boot_since_ms_ = now;
        if (load_det_.idle_card_due(now, load_last_present_ms_) &&
            present_geometry::window_presentable(SDL_GetWindowFlags(window_))) {
            begin_progress_frame();
            const bool boot_bg = draw_boot_background();
            if (!boot_bg) {
                SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
                SDL_RenderClear(renderer_);
            }
            boot_bg_for_card_ = boot_bg;
            loadscreen::View view;
            view.show = true;
            view.alpha = 1.0f;
            view.reason = loadscreen::Reason::Boot;
            view.shown_ms = now - load_boot_since_ms_;
            draw_load_card(view);
            loadblock::runtime_card_ms().store(progress::now_ms(), std::memory_order_relaxed);
            SDL_RenderPresent(renderer_);
            // nxcard: next redraw `delay` after this one ended (steady ~30 Hz, duty <= 50 % where the draw is slow)
            const uint64_t end = progress::now_ms();
            idle_delay_ms_ = progress::card_delay_ms(end - now, progress::card_period_ms());
            const uint64_t idle = load_det_.config().boot_idle_ms;
            load_last_present_ms_ = end + idle_delay_ms_ >= idle ? end + idle_delay_ms_ - idle : 0;
            if (load_boot_idle_frames_++ == 0) {
                std::fprintf(stderr, "BOOT-CARD idle redraw on (swap=%llu idle_ms=%llu)\n",
                             static_cast<unsigned long long>(swap_count_),
                             static_cast<unsigned long long>(load_det_.config().boot_idle_ms));
            }
        }
        return std::min<int>(timeout_us, static_cast<int>(load_det_.config().boot_idle_ms * 1000));
    }
    uint64_t idle_delay_ms_{};
    bool boot_bg_for_card_{false};

    // yoshiseam NWIIU_PRESENT_HOLD: true = skip this swap's present (window keeps the previous frame).
    // yoshismooth: per-flip spike log (NWIIU_SPIKE_LOG=1, threshold NWIIU_SPIKE_MS, default 20).
    void spike_step() {
        static const bool on = framespike::parse_enabled(NWII_CACHED_GETENV("NWIIU_SPIKE_LOG"));
        if (!on) return;
        if (!spike_log_.on()) {
            // yoshislow: vblank of the flip cap (NWIIU_FPS_CAP, default 60) for the vsync-quantisation rule.
            const uint64_t cap = framespike::parse_ms(NWII_CACHED_GETENV("NWIIU_FPS_CAP"), 60);
            spike_log_ = framespike::Log(true, framespike::parse_ms(NWII_CACHED_GETENV("NWIIU_SPIKE_MS"), 20),
                                         1000.0 / static_cast<double>(cap));
        }
        const auto now = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - spike_last_).count();
        spike_last_ = now;
        framespike::Sample c;
        if (shader_async::enabled()) c.async_skipped = shader_async::queue().stats().skipped_draws;
        const auto pc = progress::read();
        c.async_built = pc.live_async;
        c.live_pipeline = pc.live_pipeline;
        c.live_translate = pc.live_translate;
        if (gpu_) c.pipelines = gpu_->pipeline_count();
        c.tex_late = tex_preload_stats_.miss_announced + tex_preload_stats_.miss_unknown;
        c.tex_adopt_ns = tex_preload_stats_.ns_adopt;
        c.holds = spike_holds_;
        c.rt_busy_ns = live_busy_total_ns_.load(std::memory_order_relaxed);
        c.guest_wait_ns = live_fence_total_ns_.load(std::memory_order_relaxed);
        c.cmds = live_cmds_total_.load(std::memory_order_relaxed);
        c.pace_ns = framespike::g_pace_sleep_ns.load(std::memory_order_relaxed);
        c.idle_ns = framespike::g_idle_sleep_ns.load(std::memory_order_relaxed);
        c.swap_ns = last_swap_ns_;
        c.so_wait_ns = so_spike_ns_;  // yoshislow + socpu: monotonic SO ns (batch flush waits, unbatched round trips, CPU jobs)
        const std::string line = spike_log_.step(swap_count_, ms, c);
        if (!line.empty()) framelog::print("%s\n", line.c_str());
    }

    bool present_hold_step(bool card_showing) {
        static const bool swap_log = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_SWAP_SKIP_LOG");
            return v != nullptr && v[0] != '\0' && v[0] != '0';
        }();
        if ((!hold_gate_.config().enabled && !swap_log) || !shader_async::enabled()) {
            return false;
        }
        const uint64_t skipped = shader_async::queue().stats().skipped_draws;
        const uint32_t delta = static_cast<uint32_t>(
            std::min<uint64_t>(skipped - hold_skipped_base_, 1u << 30));
        hold_skipped_base_ = skipped;
        if (!hold_gate_.config().enabled) {
            // yoshitrans NWIIU_SWAP_SKIP_LOG=1: per-swap evidence with the hold off (A arm).
            if (delta != 0) {
                std::fprintf(stderr, "SWAPSKIP swap=%llu skipped=%u held=0 ms=%llu\n",
                             static_cast<unsigned long long>(swap_count_), delta,
                             static_cast<unsigned long long>(progress::now_ms()));
            }
            return false;
        }
        const bool was = hold_gate_.holding();
        const bool hold = hold_gate_.step(progress::now_ms(), delta,
                                          present_hold_shown_ && !card_showing);
        if (hold) ++spike_holds_;
        const uint64_t built = shader_async::queue().stats().built;
        const uint64_t now = progress::now_ms();
        if (swap_log && (delta != 0 || hold)) {
            std::fprintf(stderr, "SWAPSKIP swap=%llu skipped=%u held=%d ms=%llu\n",
                         static_cast<unsigned long long>(swap_count_), delta, hold ? 1 : 0,
                         static_cast<unsigned long long>(now));
        }
        if (!hold && delta != 0) {
            hold_leaked_ += delta;  // a frame with skipped draws was presented after all
        }
        if (hold && !was) {
            hold_on_swap_ = swap_count_;
            hold_on_ms_ = now;
            hold_built_base_ = built;
            std::fprintf(stderr, "PRESENT-HOLD on swap=%llu skipped=%u\n",
                         static_cast<unsigned long long>(swap_count_), delta);
        } else if (was && !hold) {
            std::fprintf(stderr,
                         "PRESENT-HOLD off swap=%llu held_swaps=%llu ms=%llu built_during=%llu "
                         "episodes=%llu held_total=%llu expired=%llu leaked_skipped=%llu\n",
                         static_cast<unsigned long long>(swap_count_),
                         static_cast<unsigned long long>(swap_count_ - hold_on_swap_),
                         static_cast<unsigned long long>(now - hold_on_ms_),
                         static_cast<unsigned long long>(built - hold_built_base_),
                         static_cast<unsigned long long>(hold_gate_.episodes()),
                         static_cast<unsigned long long>(hold_gate_.held_swaps()),
                         static_cast<unsigned long long>(hold_gate_.expired()),
                         static_cast<unsigned long long>(hold_leaked_));
        }
        return hold;
    }

    void draw_load_card(const loadscreen::View& view) {
        loadblock::card_in_frame_flag().store(true, std::memory_order_relaxed);
        static const char* title = [] {
            const char* t = NWII_CACHED_GETENV("NWIIU_LOAD_TITLE");
            return t != nullptr && t[0] != '\0' ? t : "LOADING";
        }();
        const auto snap = progress::read();
        const float fraction =
            snap.replay_total != 0 && snap.replay_done < snap.replay_total
                ? static_cast<float>(snap.replay_done) / static_cast<float>(snap.replay_total)
                : -1.0f;
        char caption[96];
        std::snprintf(caption, sizeof caption, "%s  %.1f s",
                      loadscreen::reason_name(view.reason),
                      static_cast<double>(view.shown_ms) / 1000.0);
        progress::draw_loading(renderer_, title, caption, fraction, view.alpha,
                               progress::now_ms(), std::exchange(boot_bg_for_card_, false));
    }

    void dump_draw(const Gx2State& state) {
        const char* dir = NWII_CACHED_GETENV("NWIIU_SHADER_DUMP");
        if (dir == nullptr) {
            return;
        }
        if (const char* render = NWII_CACHED_GETENV("NWIIU_GPU_RENDER_SWAP");
            render != nullptr &&
            swap_count_ != std::strtoull(render, nullptr, 10)) {
            return;
        }
        std::filesystem::create_directories(dir);
        auto& memory = mem_;
        auto dump_range = [&](const char* name, uint32_t address,
                              uint32_t size) {
            const auto path = std::filesystem::path(dir) / name;
            if (!dumped_.insert(path.string()).second) {
                return;
            }
            std::vector<uint8_t> bytes(size);
            for (uint32_t i = 0; i < size; ++i) {
                bytes[i] = memory.read8(address + i, 0);
            }
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
        };
        auto dump_program = [&](const char* kind, uint32_t shader,
                                uint32_t size_offset, uint32_t data_offset) {
            if (shader == 0) {
                return std::string{"none"};
            }
            const uint32_t size = memory.read32(shader + size_offset, 0);
            const uint32_t data = gx2_shader_address(memory, shader, data_offset);
            char name[64];
            std::snprintf(name, sizeof(name), "%s_%08X_%u.bin", kind, data,
                          size);
            const auto path = std::filesystem::path(dir) / name;
            if (!dumped_.insert(path.string()).second) {
                return std::string{name};
            }
            std::vector<uint8_t> bytes(size);
            for (uint32_t i = 0; i < size; ++i) {
                bytes[i] = memory.read8(data + i, 0);
            }
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
            return std::string{name};
        };
        const auto vs = dump_program("vs", state.vertex_shader_address, 0xD0,
                                     0xD4);
        const auto ps = dump_program("ps", state.pixel_shader_address, 0xA4,
                                     0xA8);
        const auto fs = dump_program("fs", state.fetch_shader_address, 0x08,
                                     0x0C);
        if (state.vertex_shader_address != 0) {
            dump_range("vs_regs.bin", state.vertex_shader_address, 0xD0);
            char object_name[64];
            std::snprintf(object_name, sizeof(object_name),
                          "vs_object_%08X.bin", state.vertex_shader_address);
            dump_range(object_name, state.vertex_shader_address, 0x128);
            const uint32_t attrib_count =
                memory.read32(state.vertex_shader_address + 0x104, 0);
            const uint32_t attrib_vars =
                memory.read32(state.vertex_shader_address + 0x108, 0);
            if (attrib_count > 0 && attrib_count <= 32 && attrib_vars != 0) {
                char attrib_name[64];
                std::snprintf(attrib_name, sizeof(attrib_name),
                              "vs_attribs_%08X_%u.bin", attrib_vars,
                              attrib_count);
                dump_range(attrib_name, attrib_vars, attrib_count * 16);
            }
        }
        if (state.pixel_shader_address != 0) {
            dump_range("ps_regs.bin", state.pixel_shader_address, 0xA4);
            char object_name[64];
            std::snprintf(object_name, sizeof(object_name),
                          "ps_object_%08X.bin", state.pixel_shader_address);
            dump_range(object_name, state.pixel_shader_address, 0xE8);
            // The Latte constant-cache bank can differ from the GX2 API
            // uniform-block location. Preserve the shader's declared block
            // table so a fallback can be matched to the game's binding slots.
            const uint32_t block_count =
                memory.read32(state.pixel_shader_address + 0xB0, 0);
            const uint32_t blocks =
                memory.read32(state.pixel_shader_address + 0xB4, 0);
            if (block_count > 0 && block_count <= 32 && blocks != 0) {
                char blocks_name[80];
                std::snprintf(blocks_name, sizeof(blocks_name),
                              "ps_uniform_blocks_%08X_%u.bin", blocks,
                              block_count);
                dump_range(blocks_name, blocks, block_count * 12);
            }
        }
        std::ofstream log(std::filesystem::path(dir) / "draws.log",
                          std::ios::app);
        log << "draw#" << state.draw_count << " vs=" << vs << " ps=" << ps
            << " fs=" << fs << " mode=" << state.last_draw.mode
            << " count=" << state.last_draw.count
            << " indexed=" << state.last_draw.indexed
            << " index_type=" << state.last_draw.index_type;
        if (state.fetch_shader_address != 0) {
            log << " fs_attribs="
                << memory.read32(state.fetch_shader_address + 0x10, 0);
        }
        for (size_t i = 0; i < state.attribute_buffers.size(); ++i) {
            const auto& buffer = state.attribute_buffers[i];
            if (buffer.valid) {
                log << " ab" << i << "=@" << std::hex << buffer.address
                    << std::dec << "+" << buffer.size << "/" << buffer.stride;
            }
        }
        for (size_t i = 0; i < state.pixel_texture_addresses.size(); ++i) {
            if (state.pixel_texture_addresses[i] != 0) {
                log << " tex" << i << "=@" << std::hex
                    << state.pixel_texture_addresses[i] << std::dec;
            }
        }
        log << '\n';
    }

    // Marks cached GPU texture signatures overlapping the invalidated ranges
    // (or all of them for a rangeless TEXTURE invalidate) for re-validation
    // at their next use.
    template <typename Map>
    static void invalidate_signatures(
        Map& signatures,
        const std::vector<std::pair<uint32_t, uint32_t>>& ranges,
        bool recheck_all) {
        for (auto& [key, state] : signatures) {
            bool hit = recheck_all;
            const uint32_t image = std::get<0>(key.first);
            const uint32_t recorded_size = std::get<4>(key.first);
            const uint32_t image_size =
                recorded_size != 0 ? recorded_size : 0x1000u;
            for (const auto& [buffer, size] : ranges) {
                if (hit) {
                    break;
                }
                hit = size == 0xFFFFFFFFu ||
                      (image < buffer + size && buffer < image + image_size);
            }
            if (hit) {
                texture_signature_invalidate(state);
            }
        }
    }

    void evict_invalidated_textures(
        const std::vector<std::pair<uint32_t, uint32_t>>& ranges,
        bool recheck_all = false) {
        if (!snapshot_async()) {
            invalidate_signatures(gpu_texture_sigs_, ranges, recheck_all);
            invalidate_signatures(gpu_layered_sigs_, ranges, recheck_all);
        }
        if (ranges.empty()) {
            return;
        }
        for (auto it = textures_.begin(); it != textures_.end();) {
            const uint32_t image = std::get<0>(it->first.first);
            const uint32_t recorded_size = std::get<4>(it->first.first);
            const uint32_t image_size =
                recorded_size != 0 ? recorded_size : 0x1000u;
            bool overlaps = false;
            for (const auto& [buffer, size] : ranges) {
                if (size == 0xFFFFFFFFu) {
                    overlaps = true;
                    break;
                }
                if (image < buffer + size && buffer < image + image_size) {
                    overlaps = true;
                    break;
                }
            }
            if (overlaps) {
                SDL_DestroyTexture(it->second);
                it = textures_.erase(it);
            } else {
                ++it;
            }
        }
    }

    audiopace::Adaptive audio_adapt_{};   // nxaudio3
    // nxaudio4 NWIIU_AUDIO_DIRECT: guest-side service point (scheduler interrupt boundary or swap; one producer).
    // Pops every mixed AX frame straight into the device, then queues at most cap AX frames toward the target.
    bool audio_direct_{false};
    audiopace::DirectConfig audio_direct_cfg_{};
    audiopace::Direct audio_direct_ctl_{};
    audiopace::DirectGuard audio_direct_guard_{};  // nxaudiodirect
    audiopace::Tick audio_direct_tick_{};          // nxaudiofix NWIIU_AUDIO_DIRECT_TICK
    uint64_t audio_direct_last_ns_{0};
    void service_audio_direct(uint64_t now_ns) {
        struct CostTimer {  // nxaudio5: host cost of one service (beat line svc_us/point)
            uint64_t t0 = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
            ~CostTimer() {
                const uint64_t t1 = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
                audiopace::adapt_stats().service_ns.fetch_add(t1 - t0, std::memory_order_relaxed);
            }
        } cost_timer;
        uint32_t made = 0;  // nxaudiodirect: mixed AX frames the guest finished since the last point
        {
            std::array<int16_t, CafeRuntime::kAudioFrameSamples> samples;
            while (cafe_.pop_audio_frame(samples)) {
                if (!put_audio(samples.data(), samples.size() * sizeof(samples[0]))) fail("SDL_PutAudioStreamData");
                ++made;
            }
        }
        static const audiopace::AdaptConfig adapt = audiopace::parse_adapt(
            "1", NWII_CACHED_GETENV("NWIIU_AUDIO_ADAPT_MAX_MS"), NWII_CACHED_GETENV("NWIIU_AUDIO_ADAPT_MARGIN_MS"), nullptr);
        static const audiopace::GuardConfig guard = audiopace::parse_guard(NWII_CACHED_GETENV("NWIIU_AUDIO_DIRECT_SLOW"));
        const uint64_t gap = audio_direct_last_ns_ != 0 && now_ns > audio_direct_last_ns_ ? now_ns - audio_direct_last_ns_ : 0;
        audio_direct_last_ns_ = now_ns;
        const int queued = std::max(0, SDL_GetAudioStreamQueued(audio_));
        const uint32_t owed_frames = cafe_.audio_frames_pending();
        const uint32_t owed = owed_frames * audiopace::kAxFrameSamples;
        const bool loading = loadblock::episode_open_flag().load(std::memory_order_relaxed);
        // nxaudiofix NWIIU_AUDIO_DIRECT_TICK=1: real-time tick, fixed target (FLOOR_MS), no load floor / gap hold
        static const bool tick_on = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_AUDIO_DIRECT_TICK");
            const bool on = v != nullptr && v[0] == '1';
            if (on) std::fprintf(stderr, "nxaudiofix: AUDIO-DIRECT-TICK on (real time, 3 ms ticks, fixed target)\n");
            return on;
        }();
        const uint32_t have = static_cast<uint32_t>(queued) / 4 + owed;
        const uint32_t want = tick_on ? audio_direct_tick_.frames(now_ns, have, audio_direct_cfg_.floor_samples)
                                      : audio_direct_ctl_.frames(audio_direct_cfg_, adapt, gap, have, loading);
        // nxaudiodirect: backlog guard (owed >= cap: nothing; a guest under 90 % of real time for 1 s: 25 %).
        // With the tick the slow-guest rate is not used: a missed tick is skipped by the tick itself.
        static const audiopace::GuardConfig tick_guard = [] { audiopace::GuardConfig g; g.slow_on = false; return g; }();
        const uint32_t frames = audio_direct_guard_.limit(tick_on ? tick_guard : guard, audio_direct_cfg_, now_ns, gap,
                                                          made, owed_frames, want);
        if (tick_on) {
            audio_direct_tick_.commit(frames);
            audiopace::adapt_stats().tick_skipped_ms.store(audio_direct_tick_.skipped_frames() * 3,
                                                           std::memory_order_relaxed);
        }
        cafe_.service_audio_frames(frames);
        auto& st = audiopace::adapt_stats();
        st.backlog_skips.store(audio_direct_guard_.backlog_skips(), std::memory_order_relaxed);
        st.slow_entries.store(audio_direct_guard_.slow_entries(), std::memory_order_relaxed);
        st.points.fetch_add(1, std::memory_order_relaxed);
        st.point_frames.fetch_add(frames, std::memory_order_relaxed);
        const uint32_t gap_ms = static_cast<uint32_t>(gap / 1'000'000ull);
        if (gap_ms > st.max_gap_ms.load(std::memory_order_relaxed)) st.max_gap_ms.store(gap_ms, std::memory_order_relaxed);
        st.target_ms.store(tick_on ? audio_direct_cfg_.floor_samples / 48 : audio_direct_ctl_.target_samples() / 48,
                           std::memory_order_relaxed);
        st.estimate_ms.store(tick_on ? 0 : audio_direct_ctl_.estimate_samples() / 48, std::memory_order_relaxed);
        st.queued_ms.store(static_cast<uint32_t>(queued) / 192, std::memory_order_relaxed);
        st.meter_drop_ms.store(audio_meter_.dropped_bytes() / audioout::kBytesPerMs, std::memory_order_relaxed);
    }
    uint64_t audio_adapt_last_ns_{0};
    audiopace::Transit audio_transit_{};  // kavintake NWIIU_AUDIO_ADAPT_BOUND: audio in render-thread commands
    static const audiopace::BoundConfig& audio_bound() {
        static const audiopace::BoundConfig b = audiopace::parse_bound(NWII_CACHED_GETENV("NWIIU_AUDIO_ADAPT_BOUND"),
            NWII_CACHED_GETENV("NWIIU_AUDIO_ADAPT_BOUND_MS"), NWII_CACHED_GETENV("NWIIU_AUDIO_ADAPT_CATCHUP"),
            NWII_CACHED_GETENV("NWIIU_AUDIO_ADAPT_TRANSIT"));
        return b;
    }
    // interleaved stereo int16 in a command -> samples per channel
    static uint32_t audio_command_samples(size_t values) { return static_cast<uint32_t>(values / 2); }
    void service_audio() {
        std::string mode = "audio";
        if (const char* path = NWII_CACHED_GETENV("NWIIU_AUDIO_EXPERIMENT_FILE")) {
            std::ifstream file(path);
            std::string value;
            if (file >> value && (value == "no-aux" || value == "swap-clock" || value == "host-bulk" || value == "profile")) mode = value;
            if (mode != audio_experiment_mode_) {
                std::fprintf(stderr, "AUDIO-EXPERIMENT swap=%llu mode=%s\n",
                    static_cast<unsigned long long>(swap_count_), mode.c_str());
                cafe_.reset_audio_host_clock();
                audio_experiment_mode_ = mode;
            }
        }
        cafe_.set_audio_profile(mode == "profile");
        cafe_.set_audio_bulk(mode == "host-bulk");
        cafe_.set_audio_aux_enabled(mode != "no-aux");
        // nxbest3 NWIIU_AUDIO_DEVICE_CLOCK=1: the host device's queue paces AX production (runtime/audio_pace.h);
        // wins over the wall clock. Not with silent AX (no device output to measure): swap clock then.
        static const audiopace::Config device_pace = audiopace::parse(NWII_CACHED_GETENV("NWIIU_AUDIO_DEVICE_CLOCK"),
            NWII_CACHED_GETENV("NWIIU_AUDIO_DEVICE_TARGET_MS"), NWII_CACHED_GETENV("NWIIU_AUDIO_DEVICE_CAP"));
        if (audio_direct_ && mode != "swap-clock") {  // nxaudio4: the swap is one more service point
            const uint64_t now = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
            cafe_.note_audio_point(now);
            service_audio_direct(now);
            return;
        }
        if (device_pace.on && !cafe_.audio_silent() && audio_ != nullptr && mode != "swap-clock") {
            const int queued = std::max(0, SDL_GetAudioStreamQueued(audio_));
            // nxaudio3 NWIIU_AUDIO_DEVICE_ADAPT=1: the target follows the swap interval (audio_pace.h, Adaptive)
            static const audiopace::AdaptConfig adapt = audiopace::parse_adapt(
                NWII_CACHED_GETENV("NWIIU_AUDIO_DEVICE_ADAPT"), NWII_CACHED_GETENV("NWIIU_AUDIO_ADAPT_MAX_MS"),
                NWII_CACHED_GETENV("NWIIU_AUDIO_ADAPT_MARGIN_MS"), NWII_CACHED_GETENV("NWIIU_AUDIO_ADAPT_CAP"));
            uint32_t frames = 0;
            if (adapt.on) {
                const uint64_t now_ns = SDL_GetTicksNS();
                const uint64_t interval = audio_adapt_last_ns_ != 0 && now_ns > audio_adapt_last_ns_
                                              ? now_ns - audio_adapt_last_ns_ : 0;
                audio_adapt_last_ns_ = now_ns;
                // frames still owed by the guest (callbacks not begun) count as queued: no pile-up when the
                // callbacks lag behind a busy main thread
                const uint32_t owed = cafe_.audio_frames_pending() * audiopace::kAxFrameSamples;
                const auto& bound = audio_bound();
                // kavintake NWIIU_AUDIO_ADAPT_BOUND=1: cap per-swap catch-up; ADAPT_TRANSIT=1 also counts transit + ready audio
                const uint32_t have = bound.transit
                    ? audiopace::in_flight_samples(static_cast<uint32_t>(queued) / 4, audio_transit_.get(),
                                                   cafe_.audio_frames_ready(), cafe_.audio_frames_pending())
                    : static_cast<uint32_t>(queued) / 4 + owed;
                frames = audiopace::bound_frames(bound, interval, audio_adapt_.frames(device_pace, adapt, interval, have));
                auto& st = audiopace::adapt_stats();
                st.swaps.fetch_add(1, std::memory_order_relaxed);
                st.frames.fetch_add(frames, std::memory_order_relaxed);
                st.target_ms.store(audio_adapt_.target_samples() / 48, std::memory_order_relaxed);
                st.estimate_ms.store(audio_adapt_.estimate_samples() / 48, std::memory_order_relaxed);
                st.queued_ms.store(static_cast<uint32_t>(queued) / 192, std::memory_order_relaxed);
                st.meter_drop_ms.store(audio_meter_.dropped_bytes() / audioout::kBytesPerMs, std::memory_order_relaxed);
                if (bound.on) st.transit_ms.store(audio_transit_.get() / 48, std::memory_order_relaxed);
            } else {
                frames = audiopace::frames_to_queue(device_pace, static_cast<uint32_t>(queued) / 4);
            }
            cafe_.service_audio_frames(frames);
            if (audio_stats_ && swap_count_ % 300 == 0)
                std::fprintf(stderr, "AUDIO-DEVICE-CLOCK swap=%llu queued_ms=%d frames=%u\n",
                             static_cast<unsigned long long>(swap_count_), queued / 192, frames);
            return;
        }
        const char* clock = NWII_CACHED_GETENV("NWIIU_AUDIO_WALL_CLOCK");
        if (clock != nullptr && clock[0] == '1' && mode != "swap-clock") {
            cafe_.service_audio_clock(SDL_GetTicksNS(), audio_buffer_ms_ ? audio_buffer_ms_ : 100);
        } else {
            cafe_.service_audio_frame();
        }
    }

    // Renderer thread only. All submission paths use 48 kHz stereo S16.
    static constexpr int kAudioBytesPerMs = 48 * 2 * sizeof(int16_t);

    void finish_audio_submit(uint32_t swap, int before) {
        if (!audio_priming_ && !audio_queue_trace_) return;
        const int queued = SDL_GetAudioStreamQueued(audio_);
        if (queued < 0) fail("SDL_GetAudioStreamQueued");
        if (audio_priming_ && queued >= audio_buffer_ms_ * kAudioBytesPerMs) {
            if (!SDL_ResumeAudioStreamDevice(audio_)) fail("SDL_ResumeAudioStreamDevice");
            audio_priming_ = false;
        }
        if (audio_queue_trace_) {
            std::fprintf(stderr, "AUDIO-QUEUE swap=%u before=%d after=%d priming=%d\n",
                         swap, before, queued, static_cast<int>(audio_priming_));
        }
    }

    // wp12: every host audio put goes through here (stats + cushion policy).
    bool put_audio(const int16_t* data, size_t bytes) {
        if (bytes == 0) return true;
        if (!audio_stats_ && audio_meter_.cushion_bytes() == 0) {
            return SDL_PutAudioStreamData(audio_, data, static_cast<int>(bytes));
        }
        const int queued = std::max(0, SDL_GetAudioStreamQueued(audio_));
        const int64_t now = static_cast<int64_t>(SDL_GetTicksNS());
        const auto plan = audio_meter_.plan_put(static_cast<uint32_t>(bytes),
                                                static_cast<uint32_t>(queued), now);
        if (audio_meter_.cushion_bytes() != 0 && plan.ratio != audio_ratio_) {
            if (SDL_SetAudioStreamFrequencyRatio(audio_, plan.ratio)) audio_ratio_ = plan.ratio;
        }
        bool ok = true;
        if (plan.pad_bytes != 0) {
            audio_silence_.assign(plan.pad_bytes / sizeof(int16_t), 0);
            ok = SDL_PutAudioStreamData(audio_, audio_silence_.data(), static_cast<int>(plan.pad_bytes));
        }
        if (ok && !plan.drop) ok = SDL_PutAudioStreamData(audio_, data, static_cast<int>(bytes));
        if (audio_stats_) {
            const std::string line = audio_meter_.stats_line(now);
            if (!line.empty()) std::fprintf(stderr, "%s swap=%llu\n", line.c_str(),
                                            static_cast<unsigned long long>(swap_count_));
        }
        return ok;
    }

    // Renderer thread only. All submission paths use 48 kHz stereo S16.
    static constexpr int kAudioBytesPerMs = 48 * 2 * sizeof(int16_t);

    void finish_audio_submit(uint32_t swap, int before) {
        if (!audio_priming_ && !audio_queue_trace_) return;
        const int queued = SDL_GetAudioStreamQueued(audio_);
        if (queued < 0) fail("SDL_GetAudioStreamQueued");
        if (audio_priming_ && queued >= audio_buffer_ms_ * kAudioBytesPerMs) {
            if (!SDL_ResumeAudioStreamDevice(audio_)) fail("SDL_ResumeAudioStreamDevice");
            audio_priming_ = false;
        }
        if (audio_queue_trace_) {
            std::fprintf(stderr, "AUDIO-QUEUE swap=%u before=%d after=%d priming=%d\n",
                         swap, before, queued, static_cast<int>(audio_priming_));
        }
    }

    void queue_audio() {
        std::array<int16_t, CafeRuntime::kAudioFrameSamples> samples;
        while (cafe_.pop_audio_frame(samples)) {
            if (!put_audio(samples.data(), samples.size() * sizeof(samples[0]))) {
                fail("SDL_PutAudioStreamData");
            }
        }
    }

    static void render_event(void* context, Gx2Event event,
                             const Gx2State& state) {
        auto& self = *static_cast<WiiURenderer*>(context);
        if (self.census_on_) {  // zdeep NWIIU_DRAW_RUN_CENSUS=1 (diag, guest thread, in order)
            self.census_.on_event(event, state);
            if (event == Gx2Event::swap_scan_buffers && state.swap_count % 150 == 0) {
                std::fprintf(stderr, "%s\n",
                             drawcensus::Census::format(self.census_.take(), state.swap_count).c_str());
            }
        }
        if (self.live_) {
            self.live_record(event, state);
            return;
        }
        if (self.async_) {
            self.async_record(event, state);
            return;
        }
        self.execute(event, state, nullptr);
    }

    // Runs one GX2 event. `async` is null in sync mode (guest-side swap work
    // done here, as before); in async mode it carries what the guest thread
    // already did at record time (texture invalidates, audio frames).
    struct AsyncCommand;
    void execute(Gx2Event event, const Gx2State& state,
                 const AsyncCommand* async) {
        current_async_ = async;
        // Keep synchronous geometry experiments independent of snapshots and
        // renderer scheduling; the same immutable owners exist in both modes.
        const auto sync_experiment = async == nullptr
            ? capture_experiment_mode(state.swap_count) : CaptureExperiment::baseline;
        const bool sync_stage_profile = sync_experiment == CaptureExperiment::stage_profile ||
                                        sync_experiment == CaptureExperiment::stage_reuse ||
                                        sync_experiment == CaptureExperiment::resident_geometry;
        render_timing_ = async != nullptr ? async->timing : sync_stage_profile;
        // Size synchronous uploads once. Preserve the separate async
        // experiment's baseline and its explicit reserve control.
        uniform_reserve_ = async == nullptr || async->uniform_reserve;
        static const bool resident_gate =
            resident_geometry_gate(NWII_CACHED_GETENV("NWIIU_RESIDENT_GEOMETRY"));
        static const bool resident_control =
            NWII_CACHED_GETENV("NWIIU_CAPTURE_EXPERIMENT_FILE") != nullptr;
        if (gpu_) gpu_->stage_settings(async != nullptr ? async->stage_reuse
                                          : sync_experiment == CaptureExperiment::stage_reuse,
                                      render_timing_,state.swap_count,
                                      async != nullptr ? async->resident_geometry
                                          : resident_geometry_enabled(
                                                resident_gate, resident_control,
                                                sync_experiment == CaptureExperiment::resident_geometry));
        CostScope event_cost(render_timing_ && event != Gx2Event::swap_scan_buffers
            ? &render_cost_.events[static_cast<size_t>(event)] : nullptr);
        cpprof::EventScope cp_event(
            event == Gx2Event::draw ? cpprof::EvDraw
            : event == Gx2Event::swap_scan_buffers ? cpprof::EvSwap
            : event == Gx2Event::clear_color || event == Gx2Event::clear_depth_stencil ? cpprof::EvClear
            : event == Gx2Event::copy_scan_buffer ? cpprof::EvCopy : cpprof::EvOther);
        if (render_timing_ && event == Gx2Event::draw) ++render_cost_.draws;
        // yoshidraw NWIIU_SO_BATCH: clears, copies and swaps see every record.
        if (!so_batch_.empty() && event != Gx2Event::draw) so_flush(sobatch::NonDraw);
        if (event == Gx2Event::swap_scan_buffers) rsw_swap();  // nxrswview
        if (dtex_ && event != Gx2Event::draw) {  // nxdeltatex: a non-draw command ends the sequence
            dtex_command();
            if (event == Gx2Event::swap_scan_buffers) dtex_swap();
        }
        if (so_audit_ && event == Gx2Event::swap_scan_buffers) so_audit_swap();  // sogpu
#if defined(__SWITCH__)
        if (event == Gx2Event::swap_scan_buffers) nx_gpu_vis_swap();  // nxvis: frame boundary of the draw census
#endif
        const bool dumping = NWII_CACHED_GETENV("NWIIU_SHADER_DUMP") != nullptr;
        try {
            switch (event) {
            case Gx2Event::clear_color:
                target_dump_event(DumpEvent::clear);
                if (movie_active()) {
                    movie_cls_.on_clear(
                        surface(state.last_color_clear.args[0]).image);
                }
                clear(state);
                break;
            case Gx2Event::clear_depth_stencil:
                target_dump_event(DumpEvent::clear);
                depth_clear(state);
                break;
            case Gx2Event::draw:
                if (movie_active()) {
                    bool covered = false;
                    if (ra_ != nullptr) {  // nxresolve1: movie_on_draw looks shaders up (S1 state)
                        RaLock lock(*this);
                        ra_bind(current_live_, current_view_);
                        covered = movie_on_draw(state);
                    } else {
                        covered = movie_on_draw(state);
                    }
                    if (covered) break;
                }
                dump_draw(state);
                if (special_state_on_) {  // yoshicolour NWIIU_SPECIAL_STATE
                    if (special_state_draw(state)) break;
                    if (const Gx2State* unaliased = special_state_unalias(state)) {
                        draw(*unaliased);
                        break;
                    }
                }
                draw(state);
                break;
            case Gx2Event::copy_scan_buffer:
                target_dump_event(DumpEvent::scan_copy);
                if (movie_active() && movie_on_scan(state)) {
                    break;
                }
                {
                    CostScope cost(scan_timing_ ? &scan_cost_.copy_ns : nullptr);
                    copy_to_scan(state);
                }
                break;
            case Gx2Event::swap_scan_buffers:
                {
                    CostScope swap_cost(render_timing_ ? &render_cost_.events[
                        static_cast<size_t>(Gx2Event::swap_scan_buffers)] : nullptr);
                    const uint64_t swap_t0 = framecost::now_ns();
                    swap(state);
                    dynres_swap();  // nxscalectl
                    last_swap_ns_ = framecost::now_ns() - swap_t0;  // csgpu FTR
                    if (scan_timing_) report_scan_cost();
                }
                if (texpreload::mode() != 0) tex_preload_swap();
                if (gpu_) gpu_->stage_frame_end();
                tex_budget_sweep();
                if (render_timing_ && ++render_cost_.swaps == 30) {
                    std::fprintf(stderr,
                        "RENDER-COST swap=%u frames=%llu draws=%llu draw_ms=%.3f "
                        "uniform_ms=%.3f submit_ms=%.3f clear_ms=%.3f depth_ms=%.3f "
                        "scan_ms=%.3f swap_ms=%.3f\n",
                        state.swap_count, static_cast<unsigned long long>(render_cost_.swaps),
                        static_cast<unsigned long long>(render_cost_.draws),
                        render_cost_.draw_ns / 1e6, render_cost_.uniform_ns / 1e6,
                        render_cost_.submit_ns / 1e6,
                        render_cost_.events[static_cast<size_t>(Gx2Event::clear_color)] / 1e6,
                        render_cost_.events[static_cast<size_t>(Gx2Event::clear_depth_stencil)] / 1e6,
                        render_cost_.events[static_cast<size_t>(Gx2Event::copy_scan_buffer)] / 1e6,
                        render_cost_.events[static_cast<size_t>(Gx2Event::swap_scan_buffers)] / 1e6);
                    render_cost_ = {};
                }
                fps_tick(state.swap_count);
                if (cpprof::on()) {
                    if (const auto line = cpprof::prof().swap(state.swap_count); !line.empty())
                        framelog::print("%s\n", line.c_str());
                }
                if (ublock_) ublock_swap(state.swap_count);  // nxublock
                if (so_batch_mode_ != 0 && state.swap_count % 300 == 0) so_report(state.swap_count);
                if (so_cpu_mode_ != 0 && state.swap_count % 300 == 0) so_cpu_report(state.swap_count);
                if (const uint64_t exit_swap = exit_swap_target();
                    exit_swap != 0 && swap_count_ >= exit_swap) {
                    report_live_caches();
                    if (timeline::enabled()) timeline::flush();
                    framelog::drain();  // _Exit bypasses the writer destructor
                    // pmfix3 NWIIU_EXIT_SWAP: the data is in, stop the run
                    std::fprintf(stderr, "%s\n",
                                 progress::live_count_line(progress::read(), swap_count_,
                                                           "exit-swap").c_str());
                    inline_why_report();
                    std::fprintf(stderr, "EXIT-SWAP swap=%llu reached\n",
                                 static_cast<unsigned long long>(swap_count_));
                    std::fflush(stderr);
                    std::fflush(stdout);
#ifdef NWIIU_PGO_GEN
                    // NWIIU_PGO=gen: _Exit skips the profile writer, so write it here.
                    __llvm_profile_write_file();
#endif
#ifdef NWIIU_EDGE_TOKEN
                    nwii::runtime::edges::flush();
#endif
                    std::_Exit(0);
                }
                const int audio_before = audio_queue_trace_ ? SDL_GetAudioStreamQueued(audio_) : 0;
                if (current_live_ != nullptr) {
                    // csrender: taken on the guest thread at record time.
                    evict_invalidated_textures(current_live_->invalidates,
                                               current_live_->recheck);
                    if (!current_live_->audio.empty() &&
                        !put_audio(current_live_->audio.data(), current_live_->audio.size() * sizeof(int16_t))) {
                        fail("SDL_PutAudioStreamData");
                    }
                    if (audio_bound().on) audio_transit_.remove(audio_command_samples(current_live_->audio.size()));
                } else if (async == nullptr) {
                    {
                        auto invalidates = gx2_.take_texture_invalidates();
                        evict_invalidated_textures(
                            invalidates, gx2_.take_texture_recheck());
                    }
                    queue_audio();
                    service_audio();
                } else {
                    evict_invalidated_textures(async->invalidates);
                    if (!async->audio.empty() &&
                        !put_audio(async->audio.data(), async->audio.size() * sizeof(int16_t))) {
                        fail("SDL_PutAudioStreamData");
                    }
                    if (audio_bound().on) audio_transit_.remove(audio_command_samples(async->audio.size()));
                }
                finish_audio_submit(state.swap_count, audio_before);
                break;
            }
        } catch (const std::exception& error) {
            if (!dumping) {
                throw;
            }
            std::fprintf(stderr, "DUMP-SKIP: event=%u draw=%llu swap=%u %s\n",
                         static_cast<unsigned>(event),
                         static_cast<unsigned long long>(state.draw_count),
                         state.swap_count, error.what());
        }
    }

    // ---- asynchronous render ring --------------------------------
    struct CostScope {
        uint64_t* destination;
        std::chrono::steady_clock::time_point start;
        explicit CostScope(uint64_t* target) : destination(target),
            start(target ? std::chrono::steady_clock::now() :
                           std::chrono::steady_clock::time_point{}) {}
        ~CostScope() {
            if (destination) *destination += std::chrono::duration_cast<
                std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
        }
    };
    struct RenderCost {
        uint64_t swaps{}, draws{}, draw_ns{}, uniform_ns{}, submit_ns{};
        std::array<uint64_t, 6> events{};
    } render_cost_;
    bool uniform_reserve_{}; // render thread only
    bool render_timing_{}; // render thread only; commands carry immutable timing selection
    struct CaptureProfile {
        uint64_t draws{}, bytes{}, prepare_ns{}, collect_ns{}, texture_ns{};
        uint64_t signature_ns{}, signature_checks{}, finalize_ns{}, enqueue_ns{};
        uint32_t reports{};
        std::chrono::steady_clock::time_point last_report{};
    } capture_profile_;

    struct AsyncCommand {
        AsyncCommand(Gx2Event value, const Gx2State& source)
            : event(value), state(source) {}
        Gx2Event event{};
        Gx2State state;
        RenderSnapshot snapshot;
        bool timing{}, uniform_reserve{}, stage_reuse{}, resident_geometry{};
        std::vector<std::pair<uint32_t, uint32_t>> invalidates;
        std::set<TextureKey, KeyLess> refresh;  // cached GPU textures to re-upload
        std::vector<int16_t> audio;
    };

    // Guest-thread read of a surface descriptor (live memory, not mem_).
    Surface surface_live(uint32_t descriptor) const {
        rd32census::DescScope rd32_scope;  // nxsnapspan census tag
        auto& memory = image_.memory;
        return {
            memory.read32(descriptor + 0x04, 0),
            memory.read32(descriptor + 0x08, 0),
            memory.read32(descriptor + 0x14, 0),
            memory.read32(descriptor + 0x20, 0),
            memory.read32(descriptor + 0x24, 0),
            memory.read32(descriptor + 0x30, 0),
            memory.read32(descriptor + 0x34, 0),
            memory.read32(descriptor + 0x3C, 0),
            memory.read32(descriptor + 0x84, 0),
        };
    }

    struct CaptureVertexLayout {
        std::array<uint32_t, 0xD0 / 4> registers{};
        std::vector<uint8_t> program;
        std::vector<LatteVertexInput> inputs;
    };
    // Guest-thread only. Validate contents on every use so rewritten shaders
    // at the same address cannot reuse an obsolete vertex layout.
    std::map<std::pair<uint32_t, uint32_t>, CaptureVertexLayout, KeyLess> capture_vertex_layouts_;

    bool capture_vertex_ranges(const Gx2State& state, RenderSnapshot& snapshot,
                               SnapshotTraffic* traffic = nullptr) {
        const char* enabled = NWII_CACHED_GETENV("NWIIU_CAPTURE_VTX_RANGE");
        if (enabled == nullptr || enabled[0] != '1' ||
            NWII_CACHED_GETENV("NWIIU_RENDER_TRACE") != nullptr ||
            NWII_CACHED_GETENV("NWIIU_GPU_DRAW_TRACE") != nullptr ||
            !vtx_range_on_ || state.last_draw.count == 0 ||
            state.last_draw.count > (1u << 20)) return false;
        try {
            auto& memory = image_.memory;
            std::array<uint32_t, 0xD0 / 4> registers;
            for (size_t i = 0; i < registers.size(); ++i)
                registers[i] = memory.read32(state.vertex_shader_address + i * 4, 0);
            const auto size = memory.read32(state.fetch_shader_address + 8, 0);
            const auto address = memory.read32(state.fetch_shader_address + 12, 0);
            if (size == 0 || size > 0x100000) return false;
            static thread_local std::vector<uint8_t> program;
            program.resize(size);
            memory.read_bytes(address, program, 0);
            if (capture_vertex_layouts_.size() >= 128) capture_vertex_layouts_.clear();
            auto& layout = capture_vertex_layouts_[
                {state.vertex_shader_address, state.fetch_shader_address}];
            if (layout.program != program || layout.registers != registers) {
                auto inputs = latte_vertex_inputs(program, registers);
                layout = {registers, program, std::move(inputs)};
            }
            static thread_local std::vector<uint32_t> indices;
            const auto range = drawprep::read_indices(
                memory, drawprep_desc(state.last_draw), indices);
            if (range.empty || range.max_index - range.min_index >=
                                   drawprep::max_range_vertices) return false;
            std::vector<std::pair<uint32_t, uint64_t>> ranges;
            for (const auto& input : layout.inputs) {
                if (input.buffer >= state.attribute_buffers.size()) return false;
                const auto& buffer = state.attribute_buffers[input.buffer];
                if (!buffer.valid || drawprep::element_bytes(input.data_format) == 0)
                    return false;
                const drawprep::StreamKey key{
                    buffer.address, buffer.stride, input.offset, input.data_format,
                    input.endian, input.num_format, input.is_signed,
                    range.min_index, range.max_index - range.min_index + 1,
                    buffer.stride == 0 ? 0u : buffer.size / buffer.stride};
                uint64_t begin = 0, end = 0;
                if (drawprep::stream_span(key, begin, end)) {
                    if (end <= begin || end > (uint64_t{1} << 32)) return false;
                    ranges.emplace_back(static_cast<uint32_t>(begin), end - begin);
                }
            }
            // The software fallback decodes the entire first buffer for these
            // layouts. Retain it even when the hardware draw uses a subset.
            const auto& first = state.attribute_buffers[0];
            if (first.valid && (first.stride == 8 || first.stride == 32))
                ranges.emplace_back(first.address, first.size);
            for (const auto& [begin, bytes] : ranges) {
                if (so_live_range(begin, bytes)) continue;  // NWIIU_STREAM_OUT_LIVE
                snapshot.add(begin, bytes);
                if (traffic) traffic->add(SnapshotTraffic::vertices, begin, bytes,
                                          snapshot.page_shift);
            }
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    SharedShaderCaptures shared_shader_captures_; // guest thread only

    // yoshiroll2 NWIIU_STREAM_OUT_LIVE (runtime/gpu_written.h): stream-out targets of queued
    // draws are read live at execute time, never copied at queue time. Guest thread only.
    gpuwritten::GpuWrittenRanges so_written_;
    const bool so_live_{envparse::flag(NWII_CACHED_GETENV("NWIIU_STREAM_OUT_LIVE"))};
    uint64_t so_live_skipped_{};
    uint64_t so_guest_swaps_{};
    void note_stream_out_targets(Gx2Event event, const Gx2State& state) {
        if (!so_live_) return;
        if (event == Gx2Event::swap_scan_buffers) {
            if (++so_guest_swaps_ % 600 == 0)
                std::fprintf(stderr, "STREAM-OUT-LIVE swap=%llu ranges=%zu noted=%llu skipped=%llu\n",
                             static_cast<unsigned long long>(so_guest_swaps_), so_written_.size(),
                             static_cast<unsigned long long>(so_written_.noted()),
                             static_cast<unsigned long long>(so_live_skipped_));
            return;
        }
        if (event != Gx2Event::draw || state.stream_out.draw_mask == 0) return;
        if (so_in_now_) return;  // yarn2 SO_INLINE: records already in memory, copy them by value
        for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
            if ((state.stream_out.draw_mask & (1u << b)) != 0 && state.stream_out.draw_bytes[b] != 0)
                so_written_.note(state.stream_out.draw_address[b], state.stream_out.draw_bytes[b],
                                 so_guest_swaps_);
        }
    }
    bool so_live_range(uint32_t address, uint64_t size) {
        if (!so_live_ || !so_written_.overlaps(address, size)) return false;
        ++so_live_skipped_;
        return true;
    }

    SharedBufferCaptures shared_vertex_captures_{512, 64u << 20, 4u << 20};

    enum class CaptureExperiment { baseline, measure, shader_reuse, vertex_reuse, profile, uniform_reserve, stage_reuse, stage_profile, resident_geometry };
    CaptureExperiment capture_experiment_{CaptureExperiment::baseline};
    int capture_focus_last_{-1};
    uint64_t capture_experiment_swap_{~uint64_t{0}}, traffic_draws_{}, capture_mode_start_{};
    uint32_t traffic_samples_{};
    SnapshotTraffic::Totals traffic_totals_;
    CaptureExperiment capture_experiment_mode(uint64_t swap) {
        static const char* path = NWII_CACHED_GETENV("NWIIU_CAPTURE_EXPERIMENT_FILE");
        if (path == nullptr) return CaptureExperiment::baseline;
        if (capture_experiment_swap_ == swap) return capture_experiment_;
        capture_experiment_swap_ = swap;
        std::string text;
        std::ifstream(path) >> text;
        const auto next = text == "resident-geometry" ? CaptureExperiment::resident_geometry
            : text == "stage-profile" ? CaptureExperiment::stage_profile
            : text == "stage-reuse" ? CaptureExperiment::stage_reuse
            : text == "uniform-reserve" ? CaptureExperiment::uniform_reserve
            : text == "profile" ? CaptureExperiment::profile
            : text == "measure" ? CaptureExperiment::measure
            : text == "vertex-reuse" ? CaptureExperiment::vertex_reuse
            : text == "shader-reuse" ? CaptureExperiment::shader_reuse
                                     : CaptureExperiment::baseline;
        if (next != capture_experiment_) {
            const auto& stats = shared_shader_captures_.stats();
            std::fprintf(stderr,
                "CAPTURE-EXPERIMENT swap=%llu mode=%s hits=%llu misses=%llu "
                "compared=%llu cache_copied=%llu\n",
                static_cast<unsigned long long>(swap),
                next == CaptureExperiment::measure ? "measure" :
                next == CaptureExperiment::shader_reuse ? "shader-reuse" :
                next == CaptureExperiment::vertex_reuse ? "vertex-reuse" :
                next == CaptureExperiment::profile ? "profile" :
                next == CaptureExperiment::uniform_reserve ? "uniform-reserve" :
                next == CaptureExperiment::stage_reuse ? "stage-reuse" :
                next == CaptureExperiment::resident_geometry ? "resident-geometry" :
                next == CaptureExperiment::stage_profile ? "stage-profile" : "baseline",
                static_cast<unsigned long long>(stats.hits),
                static_cast<unsigned long long>(stats.misses),
                static_cast<unsigned long long>(stats.compared),
                static_cast<unsigned long long>(stats.copied));
            const auto& vertex = shared_vertex_captures_.stats();
            std::fprintf(stderr,
                "VERTEX-REUSE swap=%llu mode=%s hits=%llu misses=%llu compared=%llu "
                "cache_copied=%llu fallback=%llu\n",
                static_cast<unsigned long long>(swap),
                next == CaptureExperiment::vertex_reuse ? "vertex-reuse" : "off",
                static_cast<unsigned long long>(vertex.hits),
                static_cast<unsigned long long>(vertex.misses),
                static_cast<unsigned long long>(vertex.compared),
                static_cast<unsigned long long>(vertex.copied),
                static_cast<unsigned long long>(vertex.fallback));
            capture_experiment_ = next;
            capture_mode_start_ = swap;
            capture_profile_ = {};
            traffic_draws_ = traffic_samples_ = 0;
            traffic_totals_ = {};
        }
        return next;
    }

    // Every guest range the renderer reads for this event (see the reads in
    // surface(), translate_shader(), shader_content_hash(), gpu_uniforms(),
    // the vertex stream builder, draw_indices() and decoded_pixels()).
    void async_capture(Gx2Event event, const Gx2State& state,
                       RenderSnapshot& snap, std::set<TextureKey, KeyLess>& refresh,
                       CaptureProfile* profile = nullptr,
                       SnapshotTraffic* traffic = nullptr) {
        auto& memory = image_.memory;
        note_stream_out_targets(event, state);
        const auto capture_range = [&](SnapshotTraffic::Kind kind,
                                       uint32_t address, uint64_t bytes) {
            if (so_live_range(address, bytes)) return;  // read live (NWIIU_STREAM_OUT_LIVE)
            snap.add(address, bytes);
            if (traffic) traffic->add(kind, address, bytes, snap.page_shift);
        };
        const auto descriptor = [&](uint32_t address) {
            if (address != 0) {
                capture_range(SnapshotTraffic::descriptors, address, 0x9C);
            }
        };
        // The renderer uses these descriptors without testing `valid`.
        for (const auto& buffer : state.color_buffers) {
            descriptor(buffer.args[0]);
        }
        descriptor(state.depth_buffer_address);
        descriptor(state.last_color_clear.args[0]);
        descriptor(state.last_depth_stencil_clear.args[0]);
        descriptor(state.last_scan_copy.args[0]);
        if (event != Gx2Event::draw) {
            return;
        }
        const auto program = [&](uint32_t address, uint32_t object_size,
                                 uint32_t size_offset, uint32_t data_offset) {
            if (address == 0) {
                return;
            }
            const auto capture = [&](uint32_t at, uint64_t bytes) {
                const char* enabled = NWII_CACHED_GETENV("NWIIU_SHARED_SHADER_CAPTURE");
                if (((enabled != nullptr && enabled[0] == '1') ||
                     capture_experiment_ == CaptureExperiment::shader_reuse) &&
                    shared_shader_captures_.add(memory, snap, at, bytes)) return;
                capture_range(SnapshotTraffic::shaders, at, bytes);
            };
            capture(address, object_size);
            try {
                const uint32_t size = memory.read32(address + size_offset, 0);
                const uint32_t data = gx2_shader_address(memory, address, data_offset);
                capture(data, std::min<uint32_t>(size, 0x100000u));
            } catch (...) {
            }
        };
        program(state.vertex_shader_address, 0x134, 0xD0, 0xD4);
        program(state.pixel_shader_address, 0xE8, 0xA4, 0xA8);
        program(state.fetch_shader_address, 0x20, 0x08, 0x0C);
        for (const auto* blocks :
             {&state.vertex_uniform_blocks, &state.pixel_uniform_blocks}) {
            for (const auto& block : *blocks) {
                if (block.valid) {
                    capture_range(SnapshotTraffic::uniforms, block.address, block.size);
                }
            }
        }
        if (!capture_vertex_ranges(state, snap, traffic)) {
            for (const auto& buffer : state.attribute_buffers) {
                if (buffer.valid) {
                    if (capture_experiment_ == CaptureExperiment::vertex_reuse &&
                        shared_vertex_captures_.add(memory, snap, buffer.address, buffer.size))
                        continue;
                    capture_range(SnapshotTraffic::vertices, buffer.address, buffer.size);
                }
            }
        }
        const auto& draw = state.last_draw;
        if (draw.indexed) {
            const uint32_t size =
                draw.index_type == 0 || draw.index_type == 4 ? 2u : 4u;
            capture_range(SnapshotTraffic::indices, draw.indices,
                           uint64_t{draw.count} * size);
        }
        const auto capture_textures = [&](const auto& addresses) {
            for (const uint32_t address : addresses) {
                if (address == 0) {
                    continue;
                }
                descriptor(address);
                Surface value;
                try {
                    value = surface_live(address);
                } catch (...) {
                    continue;
                }
                if (value.image == 0) {
                    continue;
                }
                const auto key = texture_key(value);
                if (native_movie::enabled() && native_movie::store().active()) {
                    // A tagged plane: the render thread only needs the tag
                    // (the pixels come from the host frame).
                    std::array<uint8_t, native_movie::kTagSize> bytes{};
                    try {
                        memory.read_bytes(value.image, bytes, 0);
                    } catch (...) {
                    }
                    if (native_movie::decode_tag(bytes).has_value()) {
                        capture_range(SnapshotTraffic::textures, value.image,
                                       native_movie::kTagSize);
                        async_known_textures_.insert(key);
                        continue;
                    }
                }
                if (texture_revalidate_ &&
                    validate_texture_signature(
                        async_guest_sigs_[key], state.swap_count,
                        [&] {
                            const auto start = profile ? std::chrono::steady_clock::now()
                                : std::chrono::steady_clock::time_point{};
                            TextureSampleSignature* cached = nullptr;
                            static const bool sample_cache_enabled = [] {
                                const char* flag = NWII_CACHED_GETENV("NWIIU_TEX_SAMPLE_CACHE");
                                return flag != nullptr && flag[0] == '1';
                            }();
                            if (sample_cache_enabled) {
                                // Keep at most 128 textures (under 8 MiB of samples).
                                // Clearing loses only a performance hint.
                                if (async_sample_sigs_.size() >= 128 &&
                                    !async_sample_sigs_.contains(key))
                                    async_sample_sigs_.clear();
                                cached = &async_sample_sigs_[key];
                            }
                            const auto signature = content_signature(memory, value, cached);
                            if (profile) {
                                profile->signature_ns += std::chrono::duration_cast<
                                    std::chrono::nanoseconds>(
                                    std::chrono::steady_clock::now() - start).count();
                                ++profile->signature_checks;
                            }
                            return signature;
                        }) ==
                        TextureValidation::changed) {
                    // Rewritten in place: re-capture it for the render thread
                    // and have it re-upload the cached GPU texture.
                    async_known_textures_.erase(key);
                    refresh.insert(key);
                }
                // Both shader stages may sample an image; key it once.
                if (async_known_textures_.insert(key).second) {
                    const uint64_t size =
                        value.image_size != 0
                            ? value.image_size
                            : uint64_t{std::max(value.pitch, value.width)} *
                                  value.height * 16u;
                    capture_range(SnapshotTraffic::textures, value.image, size);
                    ++async_texture_copies_;
                    async_texture_bytes_ += size;
                }
            }
        };
        const auto texture_start = profile ? std::chrono::steady_clock::now()
            : std::chrono::steady_clock::time_point{};
        capture_textures(state.vertex_texture_addresses);
        capture_textures(state.pixel_texture_addresses);
        if (profile) profile->texture_ns += std::chrono::duration_cast<
            std::chrono::nanoseconds>(std::chrono::steady_clock::now() - texture_start).count();
        for (const uint32_t sampler : state.pixel_sampler_addresses) {
            if (sampler != 0) {
                capture_range(SnapshotTraffic::samplers, sampler, 0x0C);
            }
        }

    }

    void async_record(Gx2Event event, const Gx2State& state) {
        static const bool profile_enabled =
            NWII_CACHED_GETENV("NWIIU_CAPTURE_TIME_PROFILE") != nullptr;
        static const size_t profile_start = envparse::count_at_least(
            NWII_CACHED_GETENV("NWIIU_GRAPHICS_PROFILE_START_SWAP"), 0, 6000);
        const auto experiment = capture_experiment_mode(state.swap_count);
        const bool live_profile = (experiment == CaptureExperiment::profile ||
            experiment == CaptureExperiment::stage_profile ||
            experiment == CaptureExperiment::resident_geometry) &&
            state.swap_count - capture_mode_start_ < 120;
        const bool profile = (live_profile ||
            (profile_enabled && state.swap_count >= profile_start)) &&
            event == Gx2Event::draw && capture_profile_.reports < 64;
        const auto start = profile ? std::chrono::steady_clock::now()
            : std::chrono::steady_clock::time_point{};
        {
            std::lock_guard lock(async_mutex_);
            if (async_error_) {
                // Surface a render-thread failure on the guest thread, like
                // the synchronous path did.
                std::rethrow_exception(async_error_);
            }
        }
        auto command = std::make_unique<AsyncCommand>(event, state);
        command->timing = live_profile;
        command->uniform_reserve = experiment == CaptureExperiment::uniform_reserve;
        command->resident_geometry = experiment == CaptureExperiment::resident_geometry;
        command->stage_reuse = experiment == CaptureExperiment::stage_reuse ||
            experiment == CaptureExperiment::stage_profile;
        const auto prepared = profile ? std::chrono::steady_clock::now() : start;
        const bool measure = event == Gx2Event::draw &&
            experiment == CaptureExperiment::measure && traffic_samples_ < 256 &&
            traffic_draws_++ % 61 == 0;
        SnapshotTraffic traffic;
        async_capture(event, state, command->snapshot, command->refresh,
                      profile ? &capture_profile_ : nullptr, measure ? &traffic : nullptr);
        const auto collected = profile ? std::chrono::steady_clock::now() : start;
        command->snapshot.finalize(image_.memory);
        if (measure) {
            traffic.account(command->snapshot, traffic_totals_);
            if (++traffic_samples_ == 256) {
                std::fprintf(stderr,
                    "CAPTURE-BYTES swap=%llu samples=%u copied=%llu overlap=%llu unknown=%llu\n",
                    static_cast<unsigned long long>(state.swap_count), traffic_samples_,
                    static_cast<unsigned long long>(traffic_totals_.copied),
                    static_cast<unsigned long long>(traffic_totals_.overlap),
                    static_cast<unsigned long long>(traffic_totals_.unknown));
                constexpr std::array<const char*, SnapshotTraffic::kinds> names{
                    "descriptors", "shaders", "uniforms", "vertices", "indices", "textures", "samplers"};
                for (size_t i = 0; i < names.size(); ++i)
                    std::fprintf(stderr, "CAPTURE-CLASS name=%s exclusive=%llu requested=%llu\n",
                        names[i], static_cast<unsigned long long>(traffic_totals_.exclusive[i]),
                        static_cast<unsigned long long>(traffic_totals_.requested[i]));
            }
        }
        // Scratch may be overwritten after this callback. Never permit a
        // missing index capture to fall back to live scratch on the renderer.
        static const bool index_scratch = [] {
            const char* flag = NWII_CACHED_GETENV("NWIIU_DL_INDEX_SCRATCH");
            return flag != nullptr && flag[0] == '1';
        }();
        if (index_scratch && event == Gx2Event::draw && state.last_draw.indexed) {
            const auto& draw = state.last_draw;
            const uint32_t width = draw.index_type == 0 || draw.index_type == 4
                ? 2u : 4u;
            if (draw.count != 0 && command->snapshot.flat_span(
                    draw.indices, uint64_t{draw.count} * width) == nullptr) {
                fail("incomplete async index capture with replay index scratch");
            }
        }
        const auto finalized = profile ? std::chrono::steady_clock::now() : start;
        if (profile) {
            ++capture_profile_.draws;
            capture_profile_.bytes += command->snapshot.size_bytes();
        }
        if (NWII_CACHED_GETENV("NWIIU_ASYNC_CAPTURE_TRACE") != nullptr &&
            event == Gx2Event::draw && state.swap_count >= 6000) {
            const auto key = std::pair{state.vertex_shader_address,
                                       state.pixel_shader_address};
            if (async_capture_reported_.size() < 32 &&
                async_capture_reported_.insert(key).second) {
                std::fprintf(stderr,
                    "ASYNC-CAPTURE swap=%llu draw=%llu vs=%08X ps=%08X "
                    "bytes=%zu count=%u indexed=%u",
                    static_cast<unsigned long long>(state.swap_count),
                    static_cast<unsigned long long>(state.draw_count),
                    key.first, key.second, command->snapshot.size_bytes(),
                    state.last_draw.count, state.last_draw.indexed);
                for (size_t i = 0; i < state.vertex_uniform_blocks.size(); ++i) {
                    const auto& v = state.vertex_uniform_blocks[i];
                    const auto& p = state.pixel_uniform_blocks[i];
                    if (v.valid) std::fprintf(stderr, " vu%zu=%u", i, v.size);
                    if (p.valid) std::fprintf(stderr, " pu%zu=%u", i, p.size);
                }
                for (size_t i = 0; i < state.attribute_buffers.size(); ++i) {
                    const auto& a = state.attribute_buffers[i];
                    if (a.valid) std::fprintf(stderr, " ab%zu=%u/%u", i, a.size, a.stride);
                }
                std::fputc('\n', stderr);
            }
        }
        const bool swap = event == Gx2Event::swap_scan_buffers;
        if (swap) {
            command->invalidates = gx2_.take_texture_invalidates();
            invalidate_signatures(async_guest_sigs_, command->invalidates,
                                  gx2_.take_texture_recheck());
            // Only the software path's cache (textures_) is evicted by
            // invalidates; the GPU texture cache never is. Re-copy only keys
            // the software path has decoded.
            std::set<TextureKey, KeyLess> software;
            {
                std::lock_guard lock(async_mutex_);
                software = async_software_keys_;
            }
            for (auto it = async_known_textures_.begin();
                 it != async_known_textures_.end();) {
                if (!software.count(*it)) {
                    ++it;
                    continue;
                }
                const uint32_t image = std::get<0>(it->first);
                const uint32_t recorded = std::get<4>(it->first);
                const uint32_t image_size = recorded != 0 ? recorded : 0x1000u;
                bool overlaps = false;
                for (const auto& [buffer, size] : command->invalidates) {
                    if (size == 0xFFFFFFFFu ||
                        (image < buffer + size && buffer < image + image_size)) {
                        overlaps = true;
                        break;
                    }
                }
                it = overlaps ? async_known_textures_.erase(it) : std::next(it);
            }
            std::array<int16_t, CafeRuntime::kAudioFrameSamples> samples;
            const size_t audio_before = command->audio.size();
            // nxaudio4: with AUDIO_DIRECT the guest side is the only producer (service_audio pushes it now)
            while (!audio_direct_ && cafe_.pop_audio_frame(samples)) {
                command->audio.insert(command->audio.end(), samples.begin(),
                                      samples.end());
            }
            if (audio_bound().on) audio_transit_.add(audio_command_samples(command->audio.size() - audio_before));
            service_audio();
        }
        cnt::add(cnt::k_snap_b, command->snapshot.size_bytes());  // nxcnt
        async_snapshot_bytes_ += command->snapshot.size_bytes();
        {
            std::lock_guard lock(async_mutex_);
            async_queue_.push_back(std::move(command));
            if (swap) {
                ++async_swaps_queued_;
            }
            ++async_commands_;
        }
        async_cv_.notify_all();
        if (profile) {
            auto& p = capture_profile_;
            const auto now = std::chrono::steady_clock::now();
            const auto ns = [](auto duration) {
                return std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count();
            };
            p.prepare_ns += ns(prepared - start);
            p.collect_ns += ns(collected - prepared);
            p.finalize_ns += ns(finalized - collected);
            p.enqueue_ns += ns(now - finalized);
            if (p.last_report == std::chrono::steady_clock::time_point{})
                p.last_report = start;
            if (now - p.last_report >= std::chrono::seconds(2)) {
                std::fprintf(stderr,
                    "CAPTURE-TIME swap=%u window_ms=%.1f draws=%llu bytes=%llu "
                    "prepare_ms=%.3f collect_ms=%.3f texture_ms=%.3f "
                    "signature_ms=%.3f checks=%llu finalize_ms=%.3f enqueue_ms=%.3f\n",
                    state.swap_count,
                    std::chrono::duration<double, std::milli>(now - p.last_report).count(),
                    static_cast<unsigned long long>(p.draws),
                    static_cast<unsigned long long>(p.bytes), p.prepare_ns / 1e6,
                    p.collect_ns / 1e6, p.texture_ns / 1e6, p.signature_ns / 1e6,
                    static_cast<unsigned long long>(p.signature_checks),
                    p.finalize_ns / 1e6, p.enqueue_ns / 1e6);
                const auto reports = p.reports + 1;
                p = {};
                p.reports = reports;
                p.last_report = now;
            }
        }
        if (swap) {
            // Flip queue depth: at most async_frames_ frames ahead of the
            // render thread (like a console swap chain / GX2WaitForVsync).
            std::unique_lock lock(async_mutex_);
            if (async_swaps_queued_ - async_swaps_done_ > async_frames_) {
                const auto start = std::chrono::steady_clock::now();
                async_done_cv_.wait(lock, [&] {
                    return async_swaps_queued_ - async_swaps_done_ <=
                               async_frames_ ||
                           async_error_ != nullptr;
                });
                async_guest_wait_us_ +=
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count();
            }
        }
    }

    void async_wake() {
        {
            std::lock_guard lock(async_mutex_);
            async_wake_ = true;
        }
        async_cv_.notify_all();
    }

    // Main thread: consume ring commands until woken (a main-thread wait
    // predicate may have changed) or the timeout passes with nothing queued.
    // Threaded mode: a guest / host thread may be held behind the prewarm tail; this (presenting)
    // thread then draws the compile card from its idle service loop. Returns the timeout to use.
    static bool tail_hold_now() {
        auto* c = shcache::ShaderCache::instance();
        return c != nullptr && c->tail_hold_active();
    }
    int service_tail_hold_card(int timeout_us) {
        if (auto* c = shcache::ShaderCache::instance(); c != nullptr && c->tail_hold_active()) {
            c->service_tail_hold();
            return std::min(timeout_us, 16000);
        }
        return timeout_us;
    }

    void async_service(int timeout_us) {
        timeout_us = service_tail_hold_card(timeout_us);
        if (!tail_hold_now()) timeout_us = service_boot_card(timeout_us);
        std::unique_lock lock(async_mutex_);
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::microseconds(timeout_us);
        for (;;) {
            if (async_wake_) {
                async_wake_ = false;
                return;
            }
            if (async_queue_.empty()) {
                if (async_cv_.wait_until(lock, deadline) ==
                        std::cv_status::timeout &&
                    async_queue_.empty()) {
                    async_wake_ = false;
                    return;
                }
                continue;
            }
            auto command = std::move(async_queue_.front());
            async_queue_.pop_front();
            const bool failed = async_error_ != nullptr;
            lock.unlock();
            const auto start = std::chrono::steady_clock::now();
            if (!failed) {
                mem_.bind(&command->snapshot);
                try {
                    execute(command->event, command->state, command.get());
                } catch (...) {
                    std::lock_guard error_lock(async_mutex_);
                    async_error_ = std::current_exception();
                }
                mem_.bind(nullptr);
            }
            async_render_us_ +=
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - start)
                    .count();
            const bool swap =
                command->event == Gx2Event::swap_scan_buffers;
            command.reset();
            lock.lock();
            if (swap || async_error_ != nullptr) {
                if (swap) {
                    ++async_swaps_done_;
                }
                if (async_error_ != nullptr) {
                    async_swaps_done_ = async_swaps_queued_;
                }
                async_done_cv_.notify_all();
            }
        }
    }

    // ---- csrender: live-read render thread (NWIIU_RENDER_THREAD) --------
    // Snapshot mode (NWIIU_ASYNC_RENDER) keeps guest-side texture validation
    // and its reduced feature set; live mode reads guest memory like the
    // synchronous path, only on the render thread.
    bool snapshot_async() const { return async_ && !live_; }

    struct SnapshotBatch {
        std::array<uint64_t, 5> bytes{}, ranges{};
        uint64_t ns{}, narrowed{}, unplanned{}, skipped{}, skipped_bytes{};
    };

    struct LiveCommand {
        SnapshotBatch snapshot_stats;  // used only on swap tickets
        Gx2Event event{};
        bool surface{};   // ordered surface request (op), not a GX2 event
        bool surface_async{};  // stage 2b: queued without a wait (predicted handled)
        bool surface_trusted{};  // nxtitle: and not a DrawDone blocker (DD_SURFACE_TRUST)
        uint64_t surface_key{};
        std::array<Gx2DescriptorCopy, 2> descriptors{};
        bool verified{};
        bool recheck{};
        Gx2SurfaceOp op{};
        Gx2State state;
        std::array<uint64_t, 5> verify{};
        std::vector<std::pair<uint32_t, uint32_t>> invalidates;
        std::vector<int16_t> audio;
        std::vector<rthread::SnapRange> snaps;  // stage 2c by-value draw inputs
        // NWIIU_NX_SNAP_TARGETS: the target descriptors, not in `snaps`
        std::array<rthread::SnapRange, SnapTargets::kMax> targets{};
        uint32_t target_count{};
        // stage 2d: content key of the DrawUse the copies were planned from
        // (0 = stage 2c set); VERIFY shadow (whole ranges, one kind each)
        uint64_t use_content{};
        uint32_t cube_mask{};   // by value (word 0 of each bound pixel texture == 3)
        bool cube_valid{};
        std::vector<rthread::SnapRange> shadow;
        std::vector<uint8_t> shadow_kind;
#if defined(NWIIU_PLATFORM_SWITCH)
        // nxlive NWIIU_NX_LIVE_READ: kind of each `snaps` entry (only filled when the word is on) + capture position
        std::vector<uint8_t> nxlive_kinds;
        nx::live::CaptureTag nxlive_at{};
        std::vector<nx::live::SkipRange> nxlive_skips;  // nxlive2 gen: ranges read live (generation at capture)
#endif
        // yarn2 NWIIU_SO_INLINE: the guest thread already wrote this stream-out
        // draw's records (=1), or its records to compare with (=2, so_check)
        bool so_inline{};
        std::shared_ptr<std::vector<uint32_t>> so_check;
        // nxgen: write-generation clock read before this command's copies
        // (write_gen.h; ~0u when the map is off)
        uint32_t gen_epoch{~0u};
        // nxdrawpkt: the display-list command this draw came from (0 = immediate / packets off)
        drawpkt::Site site{};
        // nxublock step 0b: whole uniform-block ranges served by the gen store, with capture-time generation
        std::vector<ublock::CapturedRef> ublock_refs;
        // nxdelta1 NWIIU_NX_DRAW_DELTA_STATE: the chunks of `state` that differ from the previous command's (word
        // 1: `state` itself is not written; the render thread executes its own shadow, draw_delta_state.h)
        dstate::StateDelta dstate;
        dstate::StateRefs dstate_refs;  // the descriptor-copy tables this command references (as `state` would)
    };

    // NWIIU_RENDER_THREAD_VERIFY=1: content hash of the by-reference ranges
    // of a draw, per class (texture descriptors, samplers, uniform blocks,
    // indices, vertex buffers). Taken at record and again at execute; a
    // difference is a guest write that overtook the queued draw. Bindings
    // the shader does not use are included, so the count is an upper bound.
    static constexpr std::array<const char*, 5> kLiveVerifyNames{
        "texdesc", "sampler", "ublock", "index", "vertex"};
    // When the command covers only part of a binding, this conservative
    // hash reads the whole binding live. Audit those reads separately.
    std::array<uint64_t, 5> live_ranges_hash(const Gx2State& state,
                                             const rthread::SnapView* view = nullptr,
                                             const rthread::SnapView* shadow = nullptr,
                                             rthread::SnapshotAudit* audit = nullptr) const {
        const auto& memory = image_.memory;
        std::array<rthread::RangeHash, 5> hash{};
        const auto add = [&](size_t kind, uint32_t address, uint64_t size) {
            if (address == 0 || size == 0) return;
            if (view != nullptr) {
                if (const uint8_t* p = view->find(address, size)) {
                    hash[kind].add(p, static_cast<size_t>(size));
                    return;
                }
            }
            const uint8_t* original = shadow && audit ? shadow->find(address, size) : nullptr;
            try {
                memory.visit_bytes(address, size, 0,
                    [&](const uint8_t* data, size_t count) {
                        if (original) {
                            // The guest may write live memory between a comparison and
                            // a second walk for the hash. Inspect the same sample twice.
                            thread_local std::vector<uint8_t> sample;
                            sample.assign(data, data + count);
                            data = sample.data();
                            audit->compare_live(kind, original, data, count);
                            original += count;
                        }
                        hash[kind].add(data, count);
                    });
            } catch (...) {
            }
        };
        for (const uint32_t a : state.vertex_texture_addresses) add(0, a, 0x9C);
        for (const uint32_t a : state.pixel_texture_addresses) add(0, a, 0x9C);
        for (const uint32_t a : state.pixel_sampler_addresses) add(1, a, 0x0C);
        for (const auto& b : state.vertex_uniform_blocks)
            if (b.valid) add(2, b.address, std::min<uint32_t>(b.size, 1u << 16));
        for (const auto& b : state.pixel_uniform_blocks)
            if (b.valid) add(2, b.address, std::min<uint32_t>(b.size, 1u << 16));
        const auto& draw = state.last_draw;
        if (draw.indexed && draw.indices != 0) {
            const uint64_t width = draw.index_type == 0 || draw.index_type == 4 ? 2 : 4;
            add(3, draw.indices, std::min<uint64_t>(draw.count * width, 1u << 20));
        }
        for (const auto& b : state.attribute_buffers)
            if (b.valid) add(4, b.address, std::min<uint32_t>(b.size, 1u << 16));
        std::array<uint64_t, 5> out{};
        for (size_t i = 0; i < out.size(); ++i) out[i] = hash[i].value;
        return out;
    }

    void live_rethrow() {
        std::lock_guard lock(async_mutex_);
        if (async_error_) std::rethrow_exception(async_error_);
    }

    // Report on ordinary shutdown and on the benchmark's explicit _Exit.
    void report_live_caches() const {
        if (live_uses_.keyed()) {
            std::fprintf(stderr, "SNAP-KEY equivalent=%llu ambiguous=%llu\n",
                         static_cast<unsigned long long>(live_uses_.equivalent()),
                         static_cast<unsigned long long>(live_uses_.ambiguous()));
        }
        if (live_tex_memo_) {
            const auto& memo = *live_tex_memo_;
            std::fprintf(stderr,
                         "TEX-LIVE-MEMO contiguous=%llu/%llu sampled_bytes=%llu "
                         "strided=%llu/%llu sampled_bytes=%llu evictions=%llu\n",
                         static_cast<unsigned long long>(memo.contiguous.reused),
                         static_cast<unsigned long long>(memo.contiguous.checks),
                         static_cast<unsigned long long>(memo.contiguous.bytes),
                         static_cast<unsigned long long>(memo.strided.reused),
                         static_cast<unsigned long long>(memo.strided.checks),
                         static_cast<unsigned long long>(memo.strided.bytes),
                         static_cast<unsigned long long>(memo.evictions));
        }
    }

    // ---- sogpu (so_guest.h): guest CPU access to stream-out targets ----
    // Guest thread. Installs the page watch once (live render thread only).
    void so_guest_setup() {
        so_watch_on_ = true;
        so_guest_tid_ = std::this_thread::get_id();
        set_guest_access_watch(&WiiURenderer::so_guest_watch, this);
        std::fprintf(stderr, "SO-GUEST on sync=%d audit=%d\n", so_guest_sync_ ? 1 : 0, so_audit_ ? 1 : 0);
    }
    // Guest thread, after commit: the targets this draw writes; summary per 300 swaps.
    void so_guest_note(Gx2Event event, const Gx2State& state, uint64_t ticket) {
        if (event == Gx2Event::swap_scan_buffers) {
            so_guest_swap_ = state.swap_count;
            if (state.swap_count % 300 == 0) {
                const auto& st = so_guest_stats_;
                std::fprintf(stderr,
                             "SO-GUEST-SUM swap=%llu reads=%llu writes=%llu pending_reads=%llu pending_writes=%llu "
                             "host=%llu waits=%llu wait_ms=%.3f rounds=%llu stuck=%llu targets=%zu\n",
                             static_cast<unsigned long long>(state.swap_count),
                             static_cast<unsigned long long>(st.reads), static_cast<unsigned long long>(st.writes),
                             static_cast<unsigned long long>(st.pending_reads),
                             static_cast<unsigned long long>(st.pending_writes),
                             static_cast<unsigned long long>(st.host), static_cast<unsigned long long>(st.waits),
                             st.wait_ns / 1e6, static_cast<unsigned long long>(st.rounds),
                             static_cast<unsigned long long>(st.stuck), so_targets_.size());
                std::string pcs;
                for (const auto& [pc, n] : so_guest_pcs_) {
                    if (pcs.size() > 600) break;
                    char t[64];
                    std::snprintf(t, sizeof t, " %08X=%llu/%llu", pc, static_cast<unsigned long long>(n[0]),
                                  static_cast<unsigned long long>(n[1]));
                    pcs += t;
                }
                if (!pcs.empty()) std::fprintf(stderr, "SO-GUEST-PCS swap=%llu (accesses/pending)%s\n",
                                               static_cast<unsigned long long>(state.swap_count), pcs.c_str());
                so_guest_pcs_.clear();
                so_guest_stats_ = {};
            }
            return;
        }
        if (event != Gx2Event::draw || state.stream_out.draw_mask == 0) return;
        if (so_in_now_) return;  // yarn2 SO_INLINE: nothing pending
        for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
            if ((state.stream_out.draw_mask & (1u << b)) == 0 || state.stream_out.draw_bytes[b] == 0) continue;
            so_targets_.note(state.stream_out.draw_address[b], state.stream_out.draw_bytes[b], ticket,
                             state.swap_count);
            watch_guest_pages(image_.memory, state.stream_out.draw_address[b], state.stream_out.draw_bytes[b]);
        }
    }
    static void so_guest_watch(void* ctx, uint32_t address, uint32_t size, uint32_t pc, bool write) {
        auto* self = static_cast<WiiURenderer*>(ctx);
        if (self->so_in_record_ || std::this_thread::get_id() != self->so_guest_tid_) return;
        self->so_guest_access(address, size, pc, write);
    }
    void so_guest_access(uint32_t address, uint32_t size, uint32_t pc, bool write) {
        const uint64_t t = so_targets_.newest(address, size);
        if (t == 0) return;
        auto& st = so_guest_stats_;
        ++(write ? st.writes : st.reads);
        if (pc == 0) ++st.host;
        const uint64_t c = live_ring_->completed();
        const uint64_t pm = so_pending_min_.load(std::memory_order_seq_cst);
        const bool pending = !soguest::landed(t, c, pm);
        if (pending) ++(write ? st.pending_writes : st.pending_reads);
        if (so_guest_pcs_.size() < 64 || so_guest_pcs_.count(pc)) {
            auto& n = so_guest_pcs_[pc];
            ++n[0];
            n[1] += pending;
        }
        if (so_guest_logged_ < 400 && (pending || so_guest_logged_ < 40)) {
            ++so_guest_logged_;
            const auto* r = so_targets_.find(address, size);
            std::fprintf(stderr,
                         "SO-GUEST %s pc=%08X at=%08X+%u range=%08llX+%llu t=%llu completed=%llu pmin=%llu "
                         "submitted=%llu swap=%llu pending=%d\n",
                         write ? "write" : "read", pc, address, size,
                         static_cast<unsigned long long>(r ? r->begin : 0),
                         static_cast<unsigned long long>(r ? r->end - r->begin : 0),
                         static_cast<unsigned long long>(t), static_cast<unsigned long long>(c),
                         static_cast<unsigned long long>(pm),
                         static_cast<unsigned long long>(live_ring_->submitted()),
                         static_cast<unsigned long long>(so_guest_swap_), pending ? 1 : 0);
        }
        if (!pending || !so_guest_sync_) return;
        struct Ops {
            WiiURenderer* r;
            uint64_t completed() { return r->live_ring_->completed(); }
            uint64_t submitted() { return r->live_ring_->submitted(); }
            uint64_t pending_min() { return r->so_pending_min_.load(std::memory_order_seq_cst); }
            void request() { r->so_flush_req_.store(true, std::memory_order_seq_cst); }
            bool wait(uint64_t ticket) { r->live_wait(ticket, rthread::kFenceDrawDone); return true; }
        } ops{this};
        const auto t0 = std::chrono::steady_clock::now();
        uint32_t rounds = 0;
        const bool ok = soguest::sync_until_landed(t, ops, &rounds);
        ++st.waits;
        st.rounds += rounds;
        st.wait_ns += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - t0).count());
        if (!ok) ++st.stuck;
    }

    // Guest thread: block until `ticket` commands are executed.
    void live_wait(uint64_t ticket, int kind) {
        if (live_ring_->completed() >= ticket) return;
        const auto start = std::chrono::steady_clock::now();
        const bool ok = live_ring_->wait(ticket);
        if (timeline::enabled()) {
            const auto start_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                start.time_since_epoch()).count();
            timeline::log("fence", {0, ticket}, kind, start_ns, ok);
        }
        live_fence_n_[static_cast<size_t>(kind)].fetch_add(1, std::memory_order_relaxed);
        const uint64_t waited = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - start).count());
        live_fence_ns_[static_cast<size_t>(kind)].fetch_add(waited, std::memory_order_relaxed);
        live_fence_total_ns_.fetch_add(waited, std::memory_order_relaxed);  // csgpu FTR
        live_fence_cum_ns_[static_cast<size_t>(kind)].fetch_add(waited, std::memory_order_relaxed);  // ddfast
        if (!ok) live_rethrow();
    }

    // ---- yarn2 NWIIU_SO_INLINE (guest thread) ---------------------------------
    // A stream-out draw whose kernel has a CPU program runs here, at the GX2
    // draw call, on guest memory as it is now: exactly the bytes the queued
    // draw's by-value copies would carry. The records are in memory when the
    // call returns; the queued command is marked so_inline, its targets are not
    // "GPU-written" (later draws copy the records by value at queue time) and
    // the render thread only invalidates its stream cache, in order.
    // Stays on the render thread (as before): no by-value copies
    // (NWIIU_RENDER_THREAD_SNAP off), NWIIU_SO_CPU != 1, indexed / instanced,
    // no CPU program, a refused job, or inputs / targets that a render-thread
    // stream-out job wrote in the last 600 swaps (a chain stays together).
    // =2 verify: the queue is drained first (every earlier landing is in
    // memory), the records ride on the command and the render thread compares
    // them with its own CPU result (SO-YARN inline_*); nothing is inlined.
    struct SoInlineKernel {
        std::vector<LatteVertexInput> inputs;
        LatteStreamOutProgram program;
        socpu::Program cpu;
        socpu::SpecCache spec;
        bool ok{};
    };
    int so_in_mode_{socpu::parse_mode(std::getenv("NWIIU_SO_INLINE"))};
    bool so_in_now_{};  // live_record of an inlined stream-out draw in progress
    std::unordered_map<uint64_t, SoInlineKernel> so_in_kernels_;
    struct SoInMemo { uint64_t fp_vs{}, fp_fs{}, swap{}, key{}; };
    std::map<std::pair<uint32_t, uint32_t>, SoInMemo, KeyLess> so_in_memo_;
    uint64_t so_in_seen_inv_{}, so_in_swaps_{};
    gpuwritten::GpuWrittenRanges so_in_render_{4096, 600};
    struct SoInlineStats {
        uint64_t jobs{}, verts{}, ns{}, key_ns{}, uni_ns{}, in_ns{}, exec_ns{}, land_ns{}, waits{}, wait_ns{};
        uint64_t fb_mode{}, fb_shape{}, fb_kernel{}, fb_render{}, fb_refused{}, fb_uni{}, spec_jobs{}, ops_run{},
            ops_generic{};
    } so_in_stats_;
    SoPlanes so_in_planes_;
    std::vector<uint32_t> so_in_uni_, so_in_scalars_;
    void so_inline_swap() {
        ++so_in_swaps_;
        if (so_in_swaps_ % 300 != 0) return;
        const auto& t = so_in_stats_;
        std::fprintf(stderr,
                     "SO-INLINE swap=%llu mode=%d jobs=%llu verts=%llu us=%.0f key_us=%.0f uni_us=%.0f in_us=%.0f "
                     "exec_us=%.0f land_us=%.0f drain_waits=%llu drain_ms=%.2f fb_mode=%llu fb_shape=%llu "
                     "fb_kernel=%llu fb_render=%llu fb_refused=%llu fb_uni=%llu spec_jobs=%llu ops=%llu/%llu "
                     "kernels=%zu render_ranges=%zu\n",
                     static_cast<unsigned long long>(so_in_swaps_), so_in_mode_,
                     static_cast<unsigned long long>(t.jobs), static_cast<unsigned long long>(t.verts), t.ns / 1e3,
                     t.key_ns / 1e3, t.uni_ns / 1e3, t.in_ns / 1e3, t.exec_ns / 1e3, t.land_ns / 1e3,
                     static_cast<unsigned long long>(t.waits), t.wait_ns / 1e6,
                     static_cast<unsigned long long>(t.fb_mode), static_cast<unsigned long long>(t.fb_shape),
                     static_cast<unsigned long long>(t.fb_kernel), static_cast<unsigned long long>(t.fb_render),
                     static_cast<unsigned long long>(t.fb_refused), static_cast<unsigned long long>(t.fb_uni),
                     static_cast<unsigned long long>(t.spec_jobs), static_cast<unsigned long long>(t.ops_run),
                     static_cast<unsigned long long>(t.ops_generic), so_in_kernels_.size(), so_in_render_.size());
        so_in_stats_ = {};
    }
    // true = the records are in guest memory (the queued command is marked so_inline).
    bool so_inline_job(const Gx2State& state, std::shared_ptr<std::vector<uint32_t>>& check) {
        rd32census::Scope rd32_scope(rd32census::kStreamOut);  // nxsnapspan census tag
        const auto& so = state.stream_out;
        auto& memory = image_.memory;
        const auto to_render = [&](uint64_t& reason) {
            ++reason;
            for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b)
                if ((so.draw_mask & (1u << b)) != 0 && so.draw_bytes[b] != 0)
                    so_in_render_.note(so.draw_address[b], so.draw_bytes[b], so_in_swaps_);
            return false;
        };
        static const bool on = [] {
            const char* v = NWII_CACHED_GETENV("NWIIU_STREAM_OUT");
            return v == nullptr || v[0] != '0';
        }();
        if (!on || so_cpu_mode_ != 1 || !live_snap_ || !gpu_ || state.fetch_shader_address == 0)
            return to_render(so_in_stats_.fb_mode);
        if (state.last_draw.indexed || state.last_draw.instances > 1 || so.draw_vertices == 0)
            return to_render(so_in_stats_.fb_shape);
        for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b)
            if ((so.draw_mask & (1u << b)) != 0 && so.draw_bytes[b] != 0 &&
                so_in_render_.overlaps(so.draw_address[b], so.draw_bytes[b]))
                return to_render(so_in_stats_.fb_render);
        if (so_in_mode_ == 2) {  // verify: every earlier queued landing first
            const uint64_t w0 = cpprof::now_ns();
            live_wait(live_ring_->submitted(), rthread::kFenceSerial);
            ++so_in_stats_.waits;
            so_in_stats_.wait_ns += cpprof::now_ns() - w0;
        }
        const uint64_t t0 = cpprof::now_ns();
        // kernel: key memo per (vs, fs) like NWIIU_SO_FAST, full key once per swap
        drawprep::drain_invalidates(
            so_in_seen_inv_, state.invalidate_seq, state.invalidate_ring,
            [&](uint32_t mode, uint32_t, uint32_t) { if ((mode & 0x8u) != 0) so_in_memo_.clear(); },
            [&](uint32_t) { so_in_memo_.clear(); },
            [&](uint32_t mode) { if ((mode & 0x8u) != 0) so_in_memo_.clear(); });
        const std::pair<uint32_t, uint32_t> mkey{state.vertex_shader_address, state.fetch_shader_address};
        const uint64_t fp_vs = drawprep::shader_fingerprint(memory, mkey.first, drawprep::vs_layout);
        const uint64_t fp_fs = drawprep::shader_fingerprint(memory, mkey.second, drawprep::fs_layout);
        uint64_t key = 0;
        auto memo = so_in_memo_.find(mkey);
        const bool hit = memo != so_in_memo_.end() && memo->second.swap == so_in_swaps_ &&
                         memo->second.fp_vs == fp_vs && memo->second.fp_fs == fp_fs;
        std::optional<OwnedShaderInput> owned;
        const auto read_owned = [&] {
            OwnedShaderInput in;
            const auto words = [&](uint32_t address, uint32_t count) {
                std::vector<uint32_t> v(count);
                for (uint32_t i = 0; i < count; ++i) v[i] = memory.read32(address + i * 4, 0);
                return v;
            };
            const auto bytes = [&](uint32_t descriptor, uint32_t size_offset, uint32_t data_offset) {
                std::vector<uint8_t> v(memory.read32(descriptor + size_offset, 0));
                memory.read_bytes(memory.read32(descriptor + data_offset, 0), v, 0);
                return v;
            };
            in.vs_regs = words(state.vertex_shader_address, 0xD0 / 4);
            in.vs = bytes(state.vertex_shader_address, 0xD0, 0xD4);
            in.fs = bytes(state.fetch_shader_address, 0x08, 0x0C);
            return in;
        };
        try {
            if (hit) {
                key = memo->second.key;
            } else {
                owned.emplace(read_owned());
                key = so_fnv(owned->vs.data(), owned->vs.size(), 0xcbf29ce484222325ull);
                key = so_fnv(owned->fs.data(), owned->fs.size(), key);
                key = so_fnv(owned->vs_regs.data(), owned->vs_regs.size() * 4, key);
                so_in_memo_[mkey] = {fp_vs, fp_fs, so_in_swaps_, key};
            }
        } catch (const std::exception&) {
            return to_render(so_in_stats_.fb_kernel);
        }
        auto it = so_in_kernels_.find(key);
        if (it == so_in_kernels_.end()) {
            SoInlineKernel nk;
            try {
                if (!owned) owned.emplace(read_owned());
                nk.inputs = latte_vertex_inputs(owned->fs, owned->vs_regs);
                nk.program = translate_streamout_compute(owned->vs, owned->vs_regs, nk.inputs, so_spirv_mode_ != 1);
                bool formats = true;
                for (const auto& in : nk.inputs) formats = formats && drawprep::supported_format(in.data_format);
                if (formats) {
                    nk.cpu = socpu::compile(nk.program.glsl);
                    nk.ok = nk.cpu.ok();
                }
            } catch (const std::exception&) {
                nk.ok = false;
            }
            nk.program.spirv.clear();  // the guest side only needs the text's program
            it = so_in_kernels_.emplace(key, std::move(nk)).first;
        }
        SoInlineKernel& k = it->second;
        so_in_stats_.key_ns += cpprof::now_ns() - t0;
        if (!k.ok) return to_render(so_in_stats_.fb_kernel);
        const uint32_t vertices = so.draw_vertices;
        const uint32_t first = state.last_draw.offset;
        const uint32_t slots = static_cast<uint32_t>(k.inputs.size());
        // inputs / uniform blocks a render-thread stream-out job may still write
        for (uint32_t slot = 0; slot < slots; ++slot) {
            const auto& in = k.inputs[slot];
            if (in.buffer >= state.attribute_buffers.size()) return to_render(so_in_stats_.fb_shape);
            const auto& src = state.attribute_buffers[in.buffer];
            if (src.valid && so_in_render_.overlaps(src.address, src.size)) return to_render(so_in_stats_.fb_render);
        }
        const auto block_pending = [&](uint32_t block) {
            if (block >= state.vertex_uniform_blocks.size()) return false;
            const auto& ub = state.vertex_uniform_blocks[block];
            return ub.valid && so_in_render_.overlaps(ub.address, ub.size);
        };
        for (const auto& ref : k.program.uniform_blocks)
            if (block_pending(ref.block)) return to_render(so_in_stats_.fb_render);
        for (const uint32_t fb : k.program.fetch_blocks)
            if (block_pending(fb)) return to_render(so_in_stats_.fb_render);
        std::array<uint32_t, 12> params{vertices, slots, first, 0};
        uint32_t out_dwords = 0;
        for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
            if ((so.draw_mask & (1u << b)) == 0) continue;
            params[4 + b] = out_dwords;
            params[8 + b] = so.draw_stride[b] / 4u;
            out_dwords += vertices * (so.draw_stride[b] / 4u);
        }
        const uint64_t t1 = cpprof::now_ns();
        size_t image_words = 0;
        try {
            image_words = so_fill_uniforms(memory, state, k.program, k.cpu, so_in_uni_);
        } catch (const std::exception&) {
            return to_render(so_in_stats_.fb_uni);
        }
        socpu::Job job;
        job.slots = slots;
        job.uniforms = so_in_uni_.data();
        job.uniform_words = image_words;
        job.vertices = vertices;
        job.first = first;
        const socpu::Program* p = &k.cpu;
        if (so_spec_mode_ == 1 && !k.cpu.spec_slots.empty() &&
            socpu::eval_scalars(k.cpu, so_in_uni_.data(), image_words, so_in_scalars_)) {
            p = k.spec.get(k.cpu, socpu::spec_key(k.cpu, so_in_scalars_.data()));
            ++so_in_stats_.spec_jobs;
        }
        so_in_stats_.ops_generic += k.cpu.code.size();
        so_in_stats_.ops_run += p->code.size();
        const uint64_t t2 = cpprof::now_ns();
        so_in_stats_.uni_ns += t2 - t1;
        if (!so_fill_planes(memory, state, k.inputs, *p, first, vertices, so_in_planes_))
            return to_render(so_in_stats_.fb_shape);
        const uint64_t t3 = cpprof::now_ns();
        so_in_stats_.in_ns += t3 - t2;
        job.planes = so_in_planes_.ptr.data();
        job.plane_words = so_in_planes_.words.data();
        auto out = std::make_shared<std::vector<uint32_t>>(out_dwords, 0u);
        for (uint32_t b = 0; b < 4; ++b) {
            job.base[b] = params[4 + b];
            job.stride[b] = params[8 + b];
        }
        job.out = out->data();
        job.out_words = out->size();
        if (!socpu::run(*p, job)) return to_render(so_in_stats_.fb_refused);
        for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
            if ((so.draw_mask & (1u << b)) == 0 || so.draw_bytes[b] == 0) continue;
            if (socpu::covers(*p, b, params[8 + b])) continue;
            // words the kernel does not export keep the target's bytes (as so_cpu_land)
            std::vector<uint32_t> keep(out->begin() + params[4 + b], out->begin() + params[4 + b] + so.draw_bytes[b] / 4u);
            memory.read_bytes(so.draw_address[b],
                              std::span<uint8_t>(reinterpret_cast<uint8_t*>(out->data() + params[4 + b]),
                                                 so.draw_bytes[b]), 0);
            for (const auto& st : p->stores) {
                if (st.buffer != b) continue;
                for (uint32_t v = 0; v < vertices; ++v) {
                    const size_t w = size_t{v} * params[8 + b] + st.offset;
                    if (w < keep.size()) (*out)[params[4 + b] + w] = keep[w];
                }
            }
        }
        const uint64_t t4 = cpprof::now_ns();
        so_in_stats_.exec_ns += t4 - t3;
        if (so_in_mode_ == 2) {
            check = std::move(out);
            return false;  // the render thread lands its own result and compares
        }
        for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
            if ((so.draw_mask & (1u << b)) == 0 || so.draw_bytes[b] == 0) continue;
            const auto* bytes = reinterpret_cast<const uint8_t*>(out->data() + params[4 + b]);
            memory.write_bytes(so.draw_address[b], std::span<const uint8_t>(bytes, so.draw_bytes[b]), 0); wgen::note_write(so.draw_address[b], so.draw_bytes[b], wgen::kSrcStreamOut);
        }
        const uint64_t t5 = cpprof::now_ns();
        so_in_stats_.land_ns += t5 - t4;
        so_in_stats_.ns += t5 - t0;
        ++so_in_stats_.jobs;
        so_in_stats_.verts += vertices;
        return true;
    }

    // Guest thread (GX2DrawDone / GX2Flush with a callback): wait for the
    // newest queued command the guest could observe (dd_mode_ 0: everything
    // queued, as before). Counters print per 300 swaps (DD-FAST line).
    void dd_fence() {
        const uint64_t now = live_ring_->submitted();
#if defined(NWIIU_PLATFORM_SWITCH)
        if (nxlive_mode_ != nx::live::Mode::off) {  // nxlive: frame position of later captures
            nxlive_clock_.on_drawdone();
            nxlive_dd_.store(nxlive_clock_.dd, std::memory_order_relaxed);
            if (nxlive_mode_ == nx::live::Mode::gen) nxlive_gate_.on_drawdone(gen_map_->now());  // nxlive2
        }
#endif
        if (dd_surface_trust_ != 0) {
            // nxtitle: a trusted request was not handled after all: its fallback
            // wrote guest RAM after an earlier DrawDone returned. Drain once.
            const uint64_t bad = dd_trusted_mispredicts_.load(std::memory_order_acquire);
            if (bad != dd_trusted_seen_) {
                dd_trusted_seen_ = bad;
                live_wait(now, rthread::kFenceDrawDone);
            }
        }
        const ddfast::Plan plan = dd_tracker_.plan(dd_mode_, now, dd_so_sync_, dd_pipe_);
        const ddfast::Outcome outcome = ddfast::classify(plan, live_ring_->completed(), now,
                                                         plan.take != 0 ? live_ring_->taken() : 0);
        uint64_t waited = 0, take_waited = 0;
        if (outcome != ddfast::Outcome::fast) {
            const auto start = std::chrono::steady_clock::now();
            if (live_ring_->completed() < plan.ticket) live_wait(plan.ticket, rthread::kFenceDrawDone);
            // ddcemu =3: then only until the render thread has dequeued the rest
            if (plan.take != 0 && live_ring_->taken() < plan.take) {
                const auto t0 = std::chrono::steady_clock::now();
                const bool ok = live_ring_->wait_taken(plan.take);
                const auto t1 = std::chrono::steady_clock::now();
                take_waited = static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
                live_fence_n_[rthread::kFenceDrawDone].fetch_add(1, std::memory_order_relaxed);
                live_fence_ns_[rthread::kFenceDrawDone].fetch_add(take_waited, std::memory_order_relaxed);
                live_fence_total_ns_.fetch_add(take_waited, std::memory_order_relaxed);
                live_fence_cum_ns_[rthread::kFenceDrawDone].fetch_add(take_waited, std::memory_order_relaxed);
                if (!ok) live_rethrow();
            }
            waited = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - start).count());
        }
        const uint64_t done = live_ring_->completed();
        dd_stats_.record(plan, outcome, waited, now > done ? now - done : 0, take_waited);
    }
    // gx2async NWIIU_DD_SWAP (guest thread, GX2SwapScanBuffers): wait for the
    // previous frame and every guest-visible command, not for the whole ring
    // (dd_fast.h swap_ticket). A pending save state drains as before.
    void dd_swap_fence() {
        const uint64_t now = live_ring_->submitted();
        // A paced swap re-executes (same queue position): keep the same base.
        if (now != dd_swap_last_now_) {
            dd_swap_base_ = dd_prev_swap_ticket_;
            dd_swap_last_now_ = now;
        }
        uint64_t ticket = now;
        if (!savestate::armed())
            ticket = ddfast::swap_ticket(dd_tracker_.plan(dd_mode_, now, dd_so_sync_, dd_pipe_), dd_swap_base_, now);
        if (live_ring_->completed() < ticket) live_wait(ticket, rthread::kFenceSwap);
        const uint64_t done = live_ring_->completed();
        ++dd_swap_calls_;
        if (done < now) {
            ++dd_swap_overlap_;
            dd_swap_inflight_ += now - done;
        }
        dd_prev_swap_ticket_ = now + 1;  // the swap command is queued right after this fence
    }
    void dd_note(int reason, uint64_t ticket) { dd_tracker_.note(reason, ticket); }
    void dd_swap_line() {
        const uint64_t total = live_fence_total_ns_.load(std::memory_order_relaxed);
        const uint64_t swap_ns = live_fence_cum_ns_[rthread::kFenceSwap].load(std::memory_order_relaxed);
        const auto& st = dd_stats_;
        char text[768];
        int n = std::snprintf(text, sizeof text,
            "DD-FAST mode=%d swaps=%llu calls=%.2f/f fast=%.2f partial=%.2f full=%.2f take=%.2f,%.2fms dd_wait=%.2fms/f "
            "swap_wait=%.2fms/f guest_wait_total=%.2fms/f inflight_avg=%.1f inflight_max=%llu blockers(n/f,ms/f):",
            dd_mode_, static_cast<unsigned long long>(dd_swaps_), st.calls / 300.0, st.fast / 300.0,
            st.partial / 300.0, st.full / 300.0, st.take / 300.0, st.take_ns / 300.0 / 1e6,
            st.wait_ns / 300.0 / 1e6,
            (swap_ns - dd_swap_ns_prev_) / 300.0 / 1e6, (total - dd_total_ns_prev_) / 300.0 / 1e6,
            st.calls ? static_cast<double>(st.inflight_sum) / st.calls : 0.0,
            static_cast<unsigned long long>(st.inflight_max));
        for (int r = 0; r < ddfast::kReasons && n > 0 && static_cast<size_t>(n) < sizeof text; ++r)
            n += std::snprintf(text + n, sizeof text - n, " %s=%.2f,%.2f", ddfast::reason_name(r),
                               st.block_n[r] / 300.0, st.block_ns[r] / 300.0 / 1e6);
        if (n > 0 && static_cast<size_t>(n) < sizeof text)
            n += std::snprintf(text + n, sizeof text - n, " all=%.2f,%.2f", st.full_n / 300.0, st.full_ns / 300.0 / 1e6);
        if (dd_surface_trust_ != 0 && n > 0 && static_cast<size_t>(n) < sizeof text) {
            const int m2 = std::snprintf(text + n, sizeof text - n, " trusted=%.2f/f trusted_mispredicts=%llu",
                          dd_trusted_n_.exchange(0, std::memory_order_relaxed) / 300.0,
                          static_cast<unsigned long long>(dd_trusted_mispredicts_.load(std::memory_order_relaxed)));
            if (m2 > 0) n += m2;
        }
        if (n > 0 && static_cast<size_t>(n) < sizeof text) {
            const int m = std::snprintf(text + n, sizeof text - n, " ring_full=%.2f,%.2fms",
                                        dd_ring_full_n_ / 300.0, dd_ring_full_ns_ / 300.0 / 1e6);
            if (m > 0) n += m;
            dd_ring_full_n_ = dd_ring_full_ns_ = 0;
        }
        if (dd_swap_ && n > 0 && static_cast<size_t>(n) < sizeof text) {
            const int m = std::snprintf(text + n, sizeof text - n, " dd_swap%s: overlap=%.2f/f inflight_avg=%.1f",
                                        dd_pipe_ ? "+pipe" : "",
                                        dd_swap_calls_ ? static_cast<double>(dd_swap_overlap_) / dd_swap_calls_ : 0.0,
                                        dd_swap_overlap_ ? static_cast<double>(dd_swap_inflight_) / dd_swap_overlap_ : 0.0);
            if (m > 0) n += m;
            dd_swap_calls_ = dd_swap_overlap_ = dd_swap_inflight_ = 0;
        }
        std::fprintf(stderr, "%s\n", text);
        dd_swap_ns_prev_ = swap_ns;
        dd_total_ns_prev_ = total;
        dd_stats_ = {};
    }

    // Guest thread: queue one GX2 event. The state is by value (what the
    // console's command buffer carries); memory it points at is read live.
    void live_record(Gx2Event event, const Gx2State& state) {
        if (live_ring_->failed()) live_rethrow();
        if ((so_guest_sync_ || so_audit_) && !so_watch_on_) so_guest_setup();  // sogpu
        if (resolve_prof_ && event == Gx2Event::swap_scan_buffers)  // nxresolve0: main-thread CPU so far
            resolve_prof_->sample_main(resolveprof::thread_cpu_ns(),
                                       std::hash<std::thread::id>{}(std::this_thread::get_id()));
        if (event == Gx2Event::swap_scan_buffers) {  // nxsync28: the swapping thread is main
            if (thrcensus::t_role == thrcensus::kNone) thrcensus::set_role(thrcensus::kMain);
            thrcensus::beat(true);
        }
        so_in_record_ = true;
        struct InRecord { bool& b; ~InRecord() { b = false; } } in_record{so_in_record_};
        // yarn2 NWIIU_SO_INLINE: stream-out on the guest thread at the draw call
        bool so_inline = false;
        std::shared_ptr<std::vector<uint32_t>> so_check;
        if (so_in_mode_ != 0) {
            if (event == Gx2Event::swap_scan_buffers) so_inline_swap();
            else if (event == Gx2Event::draw && state.stream_out.draw_mask != 0)
                so_inline = so_inline_job(state, so_check);
        }
        // nxsync: guest time lost to a full ring (back pressure), DD-FAST line ring_full=
        const bool ring_full = live_ring_->submitted() - live_ring_->completed() >= live_ring_->capacity();
        const auto full_t0 = ring_full ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        LiveCommand& command = live_ring_->begin();
        if (ring_full) {
            ++dd_ring_full_n_;
            dd_ring_full_ns_ += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - full_t0).count());
        }
        // nxgen: the clock before any copy of this command (write_gen.h)
        command.gen_epoch = gen_map_ != nullptr ? gen_map_->now() : ~0u;
        command.surface = false;
        command.event = event;
        if (dstate_mode_ == dstate::Mode::off) {
            command.state = state;
        } else {  // nxdelta1: only the chunks that changed since the last queued command
            if (dstate_mode_ == dstate::Mode::verify) command.state = state;
            dstate::encode_state(*dstate_enc_, state, command.dstate, command.dstate_refs, dstate_fault_);
        }
        command.so_inline = so_inline;
        command.so_check = std::move(so_check);
        command.site = pkt_mode_ != drawpkt::Mode::off && event == Gx2Event::draw ? drawpkt::t_site : drawpkt::Site{};
        so_in_now_ = so_inline;
        struct InlineNow { bool& b; ~InlineNow() { b = false; } } inline_now{so_in_now_};
        command.recheck = false;
        command.invalidates.clear();
        command.audio.clear();
        command.verified = live_verify_ && event == Gx2Event::draw;
        if (command.verified) command.verify = live_ranges_hash(state);
        command.snaps.clear();
#if defined(NWIIU_PLATFORM_SWITCH)
        if (nxlive_mode_ != nx::live::Mode::off) {
            command.nxlive_kinds.clear();
            command.nxlive_skips.clear();
            if (event == Gx2Event::swap_scan_buffers) {
                command.nxlive_at = nxlive_clock_.tag();
                nxlive_clock_.on_swap();
                nxlive_swap_.store(nxlive_clock_.swap, std::memory_order_relaxed);
            } else {
                command.nxlive_at = event == Gx2Event::draw ? nxlive_clock_.tag_draw() : nxlive_clock_.tag();
            }
        }
#endif
        command.ublock_refs.clear();  // nxublock
        command.target_count = 0;
        command.use_content = 0;
        command.shadow.clear();
        command.shadow_kind.clear();
        dd_hit_so_ = dd_hit_other_ = false;  // ddfast: live reads noted by the snapshot capture
        if (live_snap_ && event != Gx2Event::swap_scan_buffers) {
            if (snap_clock_off_) {
                live_snap_capture(command, event, state);
            } else
#if defined(__APPLE__)
            // Snapshot diagnostics only. Keep ticks on the producer and convert
            // once on swap. Never mix them with wait or presentation clocks.
            if (live_snap_ticks_) {
                const auto start = mach_absolute_time();
                live_snap_capture(command, event, state);
                snap_elapsed_ticks_ += mach_absolute_time() - start;
            } else
#endif
            {
                const auto start = std::chrono::steady_clock::now();
                live_snap_capture(command, event, state);
                snap_batch_.ns += std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - start).count();
            }
            if (live_shadow_ && command.verified) live_shadow_capture(command, state);
        }
        if (event == Gx2Event::draw && ra_mode_ != resolve::Mode::off && latte_tex_array_enabled()) {
            if (!live_snap_) command.cube_valid = false;  // the slot's previous command
            ra_cube_by_value(command, state);
        }
        if (event == Gx2Event::swap_scan_buffers) {
            if (dres_word_.on) dynres::main_cpu_ns().store(resolveprof::thread_cpu_ns(), std::memory_order_relaxed);
            note_stream_out_targets(event, state);  // swap count + periodic log
#if defined(__APPLE__)
            if (live_snap_ticks_) {
                const auto ticks = std::exchange(snap_elapsed_ticks_, 0);
                snap_batch_.ns = ticks * snap_timebase_.numer / snap_timebase_.denom;
            }
#endif
            if (live_snap_) command.snapshot_stats = std::exchange(snap_batch_, {});
#if defined(NWIIU_PLATFORM_SWITCH)
            if (nxlive_cost_on_ && ++nxcopy_swaps_ % 300 == 0) {  // nxlive2 NWIIU_NX_LIVE_COST
                char text[1536];
                nxlive_cost_.line(text, sizeof text, nxcopy_swaps_, 300, nxlive_mode_, nxlive_gate_.marks());
                std::fprintf(stderr, "%s\n", text);
            }
#endif
            if (live_desc_) live_desc_end_frame();
            if (snap_targets_) snap_targets_end_frame();
            if (gen_map_ != nullptr) gen_end_frame();
            if (capcensus::on() && ++capcensus_swaps_ % 300 == 0)
                std::fprintf(stderr, "%s\n", capcensus_.take_line(capcensus_swaps_).c_str());
            command.invalidates = gx2_.take_texture_invalidates();
            command.recheck = gx2_.take_texture_recheck();
            std::array<int16_t, CafeRuntime::kAudioFrameSamples> samples;
            const size_t audio_before = command.audio.size();
            // nxaudio4: with AUDIO_DIRECT the guest side is the only producer (service_audio pushes it now)
            while (!audio_direct_ && cafe_.pop_audio_frame(samples)) {
                command.audio.insert(command.audio.end(), samples.begin(),
                                     samples.end());
            }
            if (audio_bound().on) audio_transit_.add(audio_command_samples(command.audio.size() - audio_before));
            service_audio();
        }
        const uint64_t ticket = live_ring_->commit();
        if (auto* ra = ra_kick_.load(std::memory_order_acquire)) {  // nxresolve1: a parked helper has work
            if (event == Gx2Event::swap_scan_buffers) ra_main_cpu_.store(resolveprof::thread_cpu_ns(), std::memory_order_relaxed);
            ra->kick();
        }
        if (delta_prof_) delta_note(event, state);  // nxdelta step 0, in ring order
        if (dstate_enc_ && event == Gx2Event::swap_scan_buffers && ++dstate_swaps_ % 300 == 0) {
            char text[320];
            dstate::format(text, sizeof text, dstate_swaps_, dstate_mode_, dstate_enc_->take(), 300.0, sizeof(Gx2State),
                           dstate_checked_.load(std::memory_order_relaxed), dstate_bad_.load(std::memory_order_relaxed));
            std::fprintf(stderr, "%s\n", text);
        }
        if (event != Gx2Event::swap_scan_buffers) {  // ddfast: what could the guest observe of this command
            if (event == Gx2Event::draw && state.stream_out.draw_mask != 0) {
                for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
                    if ((state.stream_out.draw_mask & (1u << b)) != 0 && state.stream_out.draw_bytes[b] != 0) {
                        dd_note(ddfast::kSo, ticket);
                        break;
                    }
                }
            }
            if (!live_snap_ || dd_hit_other_) dd_note(ddfast::kLiveRead, ticket);
            else if (dd_hit_so_) dd_note(ddfast::kSoRead, ticket);
        } else if (++dd_swaps_ % 300 == 0) {
            dd_swap_line();
        }
        if (so_watch_on_) so_guest_note(event, state, ticket);  // sogpu
        if (timeline::enabled() && ((ticket & 127) == 0 || event == Gx2Event::swap_scan_buffers)) {
            const bool swap = event == Gx2Event::swap_scan_buffers;
            timeline::log(swap ? "publish" : "produce", {state.swap_count + !swap, ticket});
        }
        if (live_serial_) live_wait(ticket, rthread::kFenceSerial);
    }

    // Render thread, stage 2d: publish what this shader pair reads (once per
    // pair and content key), for the guest thread's copy plan. A command whose
    // copies were planned from a different content key than the one executing
    // now counts as stale. Different keys can still have identical reads.
    void live_use_publish(const Gx2State& state, const LatteTranslation& translated) {
        const uint64_t content = current_shader_hash_;
        if (s1_live()->use_content != 0 && s1_live()->use_content != content)
            live_use_stale_.fetch_add(1, std::memory_order_relaxed);
        const rthread::UseTable::Key key{state.vertex_shader_address,
                                         state.pixel_shader_address,
                                         state.fetch_shader_address};
        LiveUseSeen* found = nullptr;
        if ((diet_ & renderdiet::kUse) != 0) {
            UseHint& h = live_use_hints_[rthread::UseTable::KeyHash{}(key) & (live_use_hints_.size() - 1)];
            if (h.seen == nullptr || !(h.key == key)) h = {key, &live_use_seen_[key]};
            found = h.seen;
        }
        auto& seen = found != nullptr ? *found : live_use_seen_[key];
        if (seen.published && seen.content == content) return;
        if (seen.published) ++seen.flips;
        if (rthread::flips_make_full(seen.flips, live_snap_flip_full_)) {
            // content keeps changing under one address triple: a plan from the last content is wrong for the
            // next draw (its unplanned bytes are read live, racing the guest). Copy everything for this key.
            seen.content = content;
            seen.full = true;
            seen.published = true;
            auto use = std::make_shared<rthread::DrawUse>();
            use->full = true;
            use->content = content;
            live_uses_.publish(key, std::move(use));
            return;
        }
        std::vector<uint8_t> instance_local;
        std::vector<uint8_t>& instance = nxmalloc::on() ? live_use_instance_ : instance_local;  // nxmalloc
        instance.assign(translated.vertex_inputs.size(), 0);
        if (instance_fetch_on()) {
            const auto& rates = fetch_rates(state);
            for (size_t i = 0; i < instance.size(); ++i)
                instance[i] = instance_rate_input(rates, translated.vertex_inputs[i].semantic) ? 1 : 0;
        }
        auto use = std::make_shared<const rthread::DrawUse>(rthread::make_draw_use(
            content, translated.vertex_inputs, instance, translated.vs_sampler_slots,
            translated.ps_sampler_slots, translated.vertex_uniform_blocks,
            translated.fragment_uniform_blocks, translated.vertex_fetch_blocks,
            translated.fragment_fetch_blocks));
        seen = {content, false, true};
        live_uses_.publish(key, std::move(use));
    }
    void live_use_mark_full(const Gx2State& state, uint64_t content) {
        const rthread::UseTable::Key key{state.vertex_shader_address,
                                         state.pixel_shader_address,
                                         state.fetch_shader_address};
        auto& seen = live_use_seen_[key];
        if (seen.published && seen.full && seen.content == content) return;
        seen = {content, true, true};
        auto use = std::make_shared<rthread::DrawUse>();
        use->full = true;
        use->content = content;
        live_uses_.publish(key, std::move(use));
    }

    // Guest thread, stage 2c: copy the by-reference inputs of a queued event
    // into the arena: for every event the colour / depth buffer descriptors
    // it may read (clears and scan copies too, so a later live read of a
    // re-initialised descriptor can never mix with a copied one), and for a
    // draw the ranges NWIIU_RENDER_THREAD_VERIFY checks. Bytes are those the
    // synchronous renderer would read at this point.
    void live_snap_capture(LiveCommand& command, Gx2Event event, const Gx2State& state) {
#if defined(NWIIU_PLATFORM_SWITCH)
        const NxCopyTimer capture_timer(nxlive_cost_on_ ? &nxlive_cost_.capture_ns : nullptr);  // nxlive2 cost
        if (nxlive_cost_on_) ++nxlive_cost_.captures;
#endif
        const uint64_t ticket = live_ring_->submitted() + 1;
        auto& plan = live_snap_plan_;
        plan.clear();
        // stage 2e: descriptors from the shared, content-checked slots
        const uint64_t desc_done = live_desc_ ? live_ring_->completed() : 0;
        const size_t desc_first = command.snaps.size();
        uint64_t planned_bytes = 0;
        // plan a range (copied at the next flush)
        note_stream_out_targets(event, state);
        // nxgen: one consumer-completed read per command for the store
        gen_index_hit_ = {};
        if (gen_store_) gen_completed_ = live_ring_->completed();
        const bool census = capcensus::on();
        if (census)
            capcensus_.begin_command(capcensus::replay_id(), gen_map_ != nullptr ? gen_map_->now() : 0,
                                     capcensus::other_entries(), gen_map_ != nullptr && gen_map_->usable(),
                                     event == Gx2Event::draw);
        const auto add = [&](uint32_t kind, uint32_t address, uint64_t size) {
            if (address == 0 || size == 0 || size > 0xFFFFFFFFull) return;
            if (dlsame::active()) [[unlikely]] {  // yoshiwaits NWIIU_NX_DL_SAME: captures of this replay
                static thread_local uint64_t unread = 0;
                const uint8_t* src = image_.memory.fast_read_span(address, size);
                // bytes not readable in place: a fresh value, so the replay never counts as "same" (conservative)
                dlsame::fold(kind, address, size,
                             src != nullptr ? dlsame::hash_bytes(src, size) : (++unread | (uint64_t{1} << 63)));
            }
            if (so_live_range(address, size)) {  // read live (NWIIU_STREAM_OUT_LIVE)
                dd_hit_so_ = true;
                return;
            }
#if defined(NWIIU_PLATFORM_SWITCH)
            if (nx::live::skip_copy(nxlive_mode_, nxlive_kinds_mask_, kind)) [[unlikely]] {
                dd_hit_other_ = true;  // read live at execute time: GX2DrawDone waits for this command
                nxlive_skip_[kind < nx::live::kKinds ? kind : 0].fetch_add(1, std::memory_order_relaxed);
                nxlive_skip_bytes_[kind < nx::live::kKinds ? kind : 0].fetch_add(size, std::memory_order_relaxed);
                return;
            }
            // nxlive2 gen: read live only when the range's write generation did not move since the last DrawDone
            if (nx::live::gen_candidate(nxlive_mode_, nxlive_kinds_mask_, kind) && gen_map_->usable()) {
                const uint32_t g = gen_map_->range_gen(address, size);
                const auto why = nxlive_gate_.decide(address, size, g);
                if (nxlive_cost_on_) nxlive_cost_.note_why(kind, why, static_cast<uint32_t>(size));
                if (why == nx::live::GenGate::kSkip) {
                    dd_hit_other_ = true;  // GX2DrawDone waits for this command
                    command.nxlive_skips.push_back({address, static_cast<uint32_t>(size), g,
                                                    static_cast<uint8_t>(kind)});
                    nxlive_skip_[kind < nx::live::kKinds ? kind : 0].fetch_add(1, std::memory_order_relaxed);
                    nxlive_skip_bytes_[kind < nx::live::kKinds ? kind : 0].fetch_add(size,
                                                                                     std::memory_order_relaxed);
                    return;
                }
            }
            const size_t nxlive_before = command.snaps.size();
            const auto nxlive_note = [&] {
                if (nxlive_mode_ == nx::live::Mode::verify && command.snaps.size() > nxlive_before)
                    nxlive_set_kind(command, command.snaps.size() - 1, kind);
            };
#else
            const auto nxlive_note = [] {};
#endif
            const CapCensusTimer timer(capcensus_, census);
            if (census) capcensus_.add(kind, address, size);
            if (live_desc_ && kind <= rthread::kSnapSampler &&
                size <= rthread::DescCache::kStride &&
                live_desc_add(command, desc_first, address, static_cast<uint32_t>(size),
                              ticket, desc_done)) {
                nxlive_note();
                return;
            }
            // nxgen: an unchanged range is served from its retained copy
            if (gen_store_ && kind >= wgen::kUblock && kind <= wgen::kVertex &&
                (gen_cfg_.kinds & (1u << kind)) != 0 &&
                size >= (kind == wgen::kUblock && ublock_whole() ? 16u : gen_cfg_.min_bytes) &&  // nxublock 0b
                gen_add(command, kind, address, size, ticket)) {
                nxlive_note();
                return;
            }
            if (!plan.empty() && plan.back().address == address && plan.back().size >= size)
                return;  // same binding again
            plan.push_back({kind, address, static_cast<uint32_t>(size)});
            planned_bytes += (size + 15) & ~uint64_t{15};
        };
        // one arena allocation for every planned range (the consumer's
        // completed count is read once, not per range), then the copies;
        // Return the final range for the narrow index scan. An allocation
        // failure or fault on that range falls back to a live index read.
        const auto flush = [&]() -> uint8_t* {
            if (plan.empty()) return nullptr;
            const CapCensusTimer timer(capcensus_, census);
#if defined(NWIIU_PLATFORM_SWITCH)
            const NxCopyTimer copy_timer(nxlive_cost_on_ ? &nxlive_cost_.flush_ns : nullptr);  // nxlive2 cost
            if (nxlive_cost_on_) ++nxlive_cost_.flushes;
#endif
            const uint64_t total = std::exchange(planned_bytes, 0);
            uint64_t offset = 0;
            uint8_t* to = total > live_snap_->capacity() ? nullptr : live_snap_->alloc(
                static_cast<size_t>(total), ticket,
                [this] { return live_ring_->completed(); },
                [this](uint64_t t) {
                    live_wait(t, rthread::kFenceSnap);
                    return true;
                },
                &offset);
            if (to == nullptr) {  // read live, as without the copy
                dd_hit_other_ = true;
                live_snap_overflow_.fetch_add(plan.size(), std::memory_order_relaxed);
                plan.clear();
                return nullptr;
            }
            uint64_t next = 0;
            uint8_t* last = nullptr;
            // Reserve the final range slots in one operation. Compact faults
            // out before publication, retaining the first flush and descriptors.
            size_t used = command.snaps.size();
            if (snap_batch_ranges_) command.snaps.resize(used + plan.size());
            for (const auto& r : plan) {
                const auto at = next;
                next += (uint64_t{r.size} + 15) & ~uint64_t{15};
                try {
                    auto& memory = image_.memory;
                    auto* dest = to + at;
                    const auto size = r.size;
                    const auto* src = memory.region_span<true, false>(r.address, size);
                    if (!src) memory.read_bytes(r.address, {dest, size}, 0);
                    else if (size == 0x9C) std::memcpy(dest, src, 0x9C);
                    else if (size == 0x0C) std::memcpy(dest, src, 0x0C);
                    else std::memcpy(dest, src, size);
                } catch (...) {
                    last = nullptr;  // unmapped: the renderer meets the fault live, as before
                    dd_hit_other_ = true;
                    continue;
                }
                last = to + at;
                const rthread::SnapRange range{r.address, r.size, offset + at};
#if defined(NWIIU_PLATFORM_SWITCH)
                if (nxlive_mode_ == nx::live::Mode::verify)
                    nxlive_set_kind(command, snap_batch_ranges_ ? used : command.snaps.size(), r.kind);
#endif
                if (snap_batch_ranges_) command.snaps[used++] = range;
                else command.snaps.push_back(range);
#if defined(NWIIU_PLATFORM_SWITCH)
                if (nxlive_cost_on_) nxlive_cost_.note_copy(r.kind, r.size);
#endif
                snap_batch_.bytes[r.kind] += r.size;
                ++snap_batch_.ranges[r.kind];
            }
            if (snap_batch_ranges_ && used < command.snaps.size()) command.snaps.resize(used);
            return last;
        };
        if (!snap_targets_ || !live_target_capture(command, state, ticket))
            live_snap_descriptors(plan, state, add);
        command.cube_valid = false;
        if (event == Gx2Event::draw) {
            const rthread::DrawUse* use = nullptr;
            uint64_t content = 0;
            if (live_snap_level_ >= 2) {
                use = live_uses_.for_capture({state.vertex_shader_address, state.pixel_shader_address,
                                              state.fetch_shader_address}, content);
                if (use != nullptr && use->full) use = nullptr;
            }
            if (use != nullptr) {
                live_snap_narrow(command, state, *use, add, flush);
                command.use_content = content;
                ++snap_batch_.narrowed;
            } else {
                live_snap_full(state, add, live_snap_vtx_max_);
                flush();
                snap_batch_.unplanned += live_snap_level_ >= 2;
            }
        } else {
            flush();
        }
        plan.clear();
        if (census) capcensus_.end_command();
    }

    // nxscanmemo census: times its scope when the draw is the sampled one.
    struct CapCensusTimer {
        capcensus::Census* census;
        std::chrono::steady_clock::time_point start{};
        CapCensusTimer(capcensus::Census& c, bool on) : census(on && c.sampling() ? &c : nullptr) {
            if (census) start = std::chrono::steady_clock::now();
        }
        ~CapCensusTimer() {
            if (census)
                census->add_time(std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - start).count());
        }
    };

    // Stage 2e (rthread::DescCache): serve one descriptor range of a command
    // from a shared slot whose bytes equal the live bytes now. false = not
    // served (fault, table full, no free slot): the caller plans the stage 2d
    // copy instead.
    bool live_desc_add(LiveCommand& command, size_t first, uint32_t address, uint32_t size,
                       uint64_t ticket, uint64_t done) {
        for (size_t i = first; i < command.snaps.size(); ++i) {
            const auto& r = command.snaps[i];
            if (r.address == address && r.size >= size) return true;  // already in this command
        }
        uint8_t buffer[rthread::DescCache::kStride];
        const uint8_t* live = image_.memory.flat_span(address, size);
        if (live == nullptr) {
            try {
                image_.memory.read_bytes(address, std::span<uint8_t>(buffer, size), 0);
            } catch (...) {
                return false;  // unmapped: the plan path meets it as before
            }
            live = buffer;
        }
        const uint64_t offset = live_desc_->get(address, size, live, ticket, done);
        if (offset == rthread::DescCache::kMiss) return false;
        command.snaps.push_back({address, size, offset});
        return true;
    }
    // NWIIU_NX_SNAP_TARGETS (snap_targets.h): the command's target descriptors as shared slot references.
    // false = not served: the caller captures them into `snaps` as without the word.
    bool live_target_capture(LiveCommand& command, const Gx2State& state, uint64_t ticket) {
        SnapTargets::Wants wants;
        bool so_live = false;
        live_snap_descriptors(std::array<LivePlanned, 0>{}, state,
                              [&](uint32_t, uint32_t address, uint32_t size) {
            so_live |= so_live_range(address, size);
            wants.add(address, size);
        });
        if (so_live) return false;  // the plan path marks those ranges as read live
        const auto live = [&](uint32_t address, uint32_t size, uint8_t* scratch) -> const uint8_t* {
            if (const uint8_t* p = image_.memory.flat_span(address, size)) return p;
            try {
                image_.memory.read_bytes(address, std::span<uint8_t>(scratch, size), 0);
            } catch (...) {
                return nullptr;
            }
            return scratch;
        };
        if (!snap_targets_->capture(wants, live, ticket, live_ring_->completed(),
                                    command.targets.data(), command.target_count))
            return false;
        if (snap_targets_verify_)
            snap_targets_->verify(wants, live, command.targets.data(), command.target_count);
        return true;
    }
    void snap_targets_end_frame() {
        snap_targets_->end_frame();
        if (++snap_targets_frames_ < 300) return;
        const auto s = snap_targets_->take_stats();
        const double f = snap_targets_frames_;
        snap_targets_frames_ = 0;
        std::fprintf(stderr, "snap-targets: reused/f=%.1f built/f=%.1f fallback/f=%.1f KB/f=%.1f checked=%llu bad=%llu\n",
                     s.reused / f, s.built / f, s.fallback / f, s.bytes / 1024.0 / f,
                     static_cast<unsigned long long>(s.checked), static_cast<unsigned long long>(s.bad));
    }

    // Guest thread, at each swap: unmap descriptors unused in the frame and
    // fold the cache counters into the RT-STATS atomics.
    void live_desc_end_frame() {
        live_desc_->end_frame();
        const auto st = live_desc_->take_stats();
        live_desc_n_[0].fetch_add(st.hits, std::memory_order_relaxed);
        live_desc_n_[1].fetch_add(st.fills, std::memory_order_relaxed);
        live_desc_n_[2].fetch_add(st.rewrites, std::memory_order_relaxed);
        live_desc_n_[3].fetch_add(st.misses, std::memory_order_relaxed);
        live_desc_mapped_.store(live_desc_->mapped(), std::memory_order_relaxed);
    }

    // nxgen (write_gen.h), guest thread: serve one ublock / index / vertex
    // range of the command with `ticket` from the retained store. true = the
    // range is in command.snaps (fast mode); false = plan the copy as before
    // (verify-only mode, store miss, fault).
    bool gen_add(LiveCommand& command, uint32_t kind, uint32_t address, uint64_t size, uint64_t ticket) {
        if (!gen_map_->usable()) return false;
        const uint32_t gen = gen_map_->range_gen(address, size);  // before the copy
        auto& memory = image_.memory;
        const auto n = static_cast<uint32_t>(size);
        const auto copy = [&](uint8_t* dest) {
            if (const uint8_t* src = memory.fast_read_span(address, n)) std::memcpy(dest, src, n);
            else memory.read_bytes(address, {dest, n}, 0);
        };
        bool hit = false, bad = false;
        uint32_t content_gen = gen;  // nxL1: names the served bytes (older than gen after a compare hit)
        const uint64_t off = gen_store_->get(address, n, gen, ticket, gen_completed_, gen_cfg_.verify,
                                             copy, &hit, &bad, &content_gen);
        if (gen_cfg_.verify && (hit || bad)) wgen::KindCounters::inc(gen_guest_.checked[kind]);
        if (bad) {
            wgen::KindCounters::inc(gen_guest_.bad[kind]);
            if (wgen::mismatch_log_slot())
                std::fprintf(stderr, "nxgen-mismatch kind=%s addr=%08X size=%u gen=%u class=%s swap=%llu\n",
                             wgen::kKindNames[kind], address, n, gen, wgen::address_class(address),
                             static_cast<unsigned long long>(state_swap_for_log()));
        }
        if (hit) {
            wgen::KindCounters::inc(gen_guest_.reuse[kind]);
            wgen::KindCounters::inc(gen_guest_.reuse_bytes[kind], n);
        } else {
            wgen::KindCounters::inc(gen_guest_.fresh[kind]);
            wgen::KindCounters::inc(gen_guest_.fresh_bytes[kind], n);
            if (gen_map_->who_enabled()) ++gen_who_[kind][gen_map_->range_who(address, size)];  // nxL1 diag
        }
        if (off == wgen::Store::kMiss || !gen_cfg_.fast) return false;
        command.snaps.push_back({address, n, off});
        if (kind == wgen::kUblock && ublock_whole()) command.ublock_refs.push_back({address, n, content_gen});  // nxublock 0b
        if (kind == wgen::kIndex) gen_index_hit_ = {address, n, content_gen, gen_store_->bytes_at(off)};
        return true;
    }
    uint64_t state_swap_for_log() const { return dd_swaps_; }
    // Guest thread, at each swap: store housekeeping; every 300 swaps one
    // "nxgen:" line (per frame: bumps by source, reuse vs fresh per kind,
    // store traffic; cumulative: verify checks and mismatches per kind).
    void gen_end_frame() {
        if (gen_store_) gen_store_->end_frame(live_ring_->completed());
        if (++gen_swaps_ % 300 != 0) return;
        constexpr double kF = 300.0;
        char text[1800];
        int n = std::snprintf(text, sizeof text, "nxgen: swap=%llu mode=%s clock=%u bumps/f",
                              static_cast<unsigned long long>(gen_swaps_),
                              gen_cfg_.fast ? (gen_cfg_.verify ? "fast+verify" : "fast") : "verify",
                              gen_map_->now());
        // room left in `text` (0 once full or after an encoding error)
        const auto room = [&]() -> size_t {
            return n > 0 && static_cast<size_t>(n) < sizeof text ? sizeof text - n : 0;
        };
        for (uint32_t i = 0; i < wgen::kSources; ++i) {
            const uint64_t v = gen_map_->bumps(static_cast<wgen::Source>(i));
            if (v != gen_bumps_prev_[i] && room()) n += std::snprintf(text + n, room(), " %s=%.1f", wgen::kSourceNames[i], (v - gen_bumps_prev_[i]) / kF);
            gen_bumps_prev_[i] = v;
        }
        if (room()) n += wgen::format_inval_modes(*gen_map_, gen_inv_prev_, kF, text + n, room());  // nxgen2
        // reuse / fresh: count and KB per frame since the last line
        auto& prev = gen_prev_;
        if (room()) n += std::snprintf(text + n, room(), " | kind(reuse/f,KB/f fresh/f,KB/f checked bad):");
        for (uint32_t k = wgen::kUblock; k < wgen::kKinds; ++k) {
            if ((gen_cfg_.kinds & (1u << k)) == 0) continue;
            auto& c = k >= wgen::kTexture ? gen_render_ : gen_guest_;
            const std::array<uint64_t, 4> now{c.reuse[k].load(std::memory_order_relaxed),
                                              c.reuse_bytes[k].load(std::memory_order_relaxed),
                                              c.fresh[k].load(std::memory_order_relaxed),
                                              c.fresh_bytes[k].load(std::memory_order_relaxed)};
            if (room()) n += std::snprintf(text + n, room(), " %s=%.1f,%.1f %.1f,%.1f %llu %llu", wgen::kKindNames[k], (now[0] - prev[k][0]) / kF,
                (now[1] - prev[k][1]) / kF / 1024.0, (now[2] - prev[k][2]) / kF,
                (now[3] - prev[k][3]) / kF / 1024.0,
                static_cast<unsigned long long>(c.checked[k].load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(c.bad[k].load(std::memory_order_relaxed)));
            prev[k] = now;
        }
        if (gen_map_->who_enabled()) {  // nxL1 diag: fresh guest-side ranges by the source of their newest bump
            if (room()) n += std::snprintf(text + n, room(), " | who(fresh/f by source):");
            for (uint32_t k = wgen::kUblock; k <= wgen::kVertex; ++k) {
                if (room()) n += std::snprintf(text + n, room(), " %s", wgen::kKindNames[k]);
                for (uint32_t i = 0; i <= wgen::kSources; ++i) {
                    if (gen_who_[k][i] != 0 && room())
                        n += std::snprintf(text + n, room(), ":%s=%.1f",
                                           i < wgen::kSources ? wgen::kSourceNames[i] : "never", gen_who_[k][i] / kF);
                    gen_who_[k][i] = 0;
                }
            }
        }
        if (gen_store_) {
            const auto st = gen_store_->take_stats();
            const auto why = gen_scan_memo_.take_why();
            if (room()) n += std::snprintf(text + n, room(), " | store mapped=%zu used_mb=%.1f fills/f=%.1f refills/f=%.1f misses/f=%.1f faults=%llu resets=%llu"
                " scan(hit/fill per f)=%.1f/%.1f scanwhy(new/collide/gen/base)=%.1f/%.1f/%.1f/%.1f",
                gen_store_->mapped(), gen_store_->used_bytes() / 1048576.0, st.fills / kF, st.refills / kF,
                st.misses / kF, static_cast<unsigned long long>(st.faults),
                static_cast<unsigned long long>(st.resets), gen_scan_hits_ / kF, gen_scan_fills_ / kF,
                why.fresh / kF, why.collide / kF, why.gen / kF, why.base / kF);
            gen_scan_hits_ = gen_scan_fills_ = 0;
            if (gen_cfg_.compare_max != 0 && room())  // nxL1
                n += std::snprintf(text + n, room(), " cmp(same/f,KB/f)=%.1f,%.1f", st.same / kF,
                                   st.same_bytes / kF / 1024.0);
        }
        if (nx_shader_bulk_ && room()) {  // nxF3a: fetch byte memo
            const uint64_t hits = shader_memo_.fetch_hits(), fresh = shader_memo_.fetch_fresh();
            n += std::snprintf(text + n, room(), " | bulk fetch_hits/f=%.1f fetch_fresh/f=%.1f",
                               (hits - gen_fetch_prev_[0]) / kF, (fresh - gen_fetch_prev_[1]) / kF);
            gen_fetch_prev_[0] = hits;
            gen_fetch_prev_[1] = fresh;
        }
        std::fprintf(stderr, "%s\n", text);
    }

    // colour / depth buffer descriptors (GX2ColorBuffer 0x9C, GX2DepthBuffer
    // 0xAC) for every event, as the snapshot capture of NWIIU_ASYNC_RENDER
    // takes them (a clear and a later draw must read the same bytes).
    struct LivePlanned {
        uint32_t kind{}, address{}, size{};
    };
    template <class Ranges, class Add>
    static void live_snap_descriptors(const Ranges& planned,
                                      const Gx2State& state, Add&& add) {
        const auto descriptor = [&](uint32_t address, uint32_t size) {
            if (address == 0) return;
            for (const auto& r : planned)
                if (r.address == address && r.size >= size) return;
            add(0, address, size);
        };
        for (const auto& buffer : state.color_buffers) descriptor(buffer.args[0], 0x9C);
        descriptor(state.depth_buffer_address, 0xAC);
        descriptor(state.last_color_clear.args[0], 0x9C);
        descriptor(state.last_depth_stencil_clear.args[0], 0xAC);
        descriptor(state.last_scan_copy.args[0], 0x9C);
    }

    // stage 2c set: every bound range of the draw (the ranges
    // NWIIU_RENDER_THREAD_VERIFY hashes). Vertex buffers over `vtx_max` stay live.
    template <class Add>
    void live_snap_full(const Gx2State& state, Add&& add, uint32_t vtx_max) {
        for (const uint32_t a : state.vertex_texture_addresses) add(0, a, 0x9C);
        for (const uint32_t a : state.pixel_texture_addresses) add(0, a, 0x9C);
        for (const uint32_t a : state.pixel_sampler_addresses) add(1, a, 0x0C);
        for (const auto& b : state.vertex_uniform_blocks)
            if (b.valid) add(2, b.address, std::min<uint32_t>(b.size, 1u << 16));
        for (const auto& b : state.pixel_uniform_blocks)
            if (b.valid) add(2, b.address, std::min<uint32_t>(b.size, 1u << 16));
        const auto& draw = state.last_draw;
        if (draw.indexed && draw.indices != 0) {
            const uint64_t width = draw.index_type == 0 || draw.index_type == 4 ? 2 : 4;
            add(3, draw.indices, std::min<uint64_t>(draw.count * width, 1u << 20));
        }
        for (const auto& b : state.attribute_buffers) {
            if (!b.valid || b.size == 0) continue;
            if (b.size > vtx_max) {
                dd_hit_other_ = true;
                ++snap_batch_.skipped;
                snap_batch_.skipped_bytes += b.size;
                continue;  // too large to copy per draw: read live
            }
            add(4, b.address, b.size);
        }
    }

    // nxresolve1 fix (nxresolves2): with NWIIU_TEX_ARRAY the cube / layer mask was never taken by value, so with the
    // resolve helper every draw was a barrier (Yoshi: helper/f=0). Only 3D (2) and 2D-array (5) slots depend on the
    // renderer's target maps; a draw without them gets ps_cube_mask's value here, from the descriptor words the
    // render thread would read (bound copy first, as TextureView does; else guest memory now, which is what the
    // snapshot captures at this point). Guest thread, at queue time, helper word on only (word off: unchanged).
    void ra_cube_by_value(LiveCommand& command, const Gx2State& state) {
        command.cube_valid = false;
        try {
            const size_t count = std::min<size_t>(state.pixel_texture_addresses.size(), 16);
            std::array<uint32_t, 16> dims{};
            bool by_value = true;
            for (size_t slot = 0; slot < count; ++slot) {
                const uint32_t d = state.pixel_texture_addresses[slot];
                if (d == 0) continue;
                const Gx2DescriptorCopy* copy = state.pixel_bindings.get(slot, d);
                dims[slot] = copy != nullptr && copy->covers(d, 4) ? copy->be32(d) : image_.memory.read32(d, 0);
                if (dims[slot] == 2u || dims[slot] == kGx2SurfaceDim2DArray) by_value = false;
            }
            static const bool nocube = [] {  // NWIIU_NX_RESOLVE_TEST=nocube: the old behaviour (control)
                const char* t = std::getenv("NWIIU_NX_RESOLVE_TEST");
                return t != nullptr && std::strcmp(t, "nocube") == 0;
            }();
            if (by_value && !nocube) {
                command.cube_mask = latte_layer_mask(count, [&](size_t slot) { return dims[slot]; },
                                                     latte_cube_enabled(), true);
                command.cube_valid = true;
            }
        } catch (...) {
            command.cube_valid = false;
            dd_hit_other_ = true;
        }
    }
    // stage 2d set: only what the pair's shaders read (snap_plan.h). Two
    // flushes: descriptors, textures, blocks and indices first (the drawn
    // vertex range comes from the copied indices), then the vertex spans.
    // The cube mask (word 0 of every bound pixel texture) travels by value.
    template <class Add, class Flush>
    void live_snap_narrow(LiveCommand& command, const Gx2State& state,
                          const rthread::DrawUse& use, Add&& add, Flush&& flush) {
        // wwhd2: with NWIIU_TEX_ARRAY the mask depends on the renderer's
        // target maps (static_array_texture), so it is computed at execute
        // time, not snapped. wwhd5: its guest inputs (every bound pixel
        // descriptor) are copied, so a descriptor the guest rewrites after
        // queueing the draw no longer changes the key (VERIFY cover_miss).
        const bool cube = cube_on() && !tex_array_on();
        rthread::PlanOptions options{vtx_range_on_, ub_oor_read_enabled(), false,
                                     tex_array_on(), state.last_draw.base_instance,
                                     instancing_on() ? state.last_draw.instances : 1u};
        options.ublock_whole = ublock_whole();  // nxublock step 0b: verify captures whole blocks
        if (cube) {
            uint32_t mask = 0;
            try {
                for (size_t slot = 0; slot < state.pixel_texture_addresses.size() && slot < 32; ++slot) {
                    const uint32_t d = state.pixel_texture_addresses[slot];
                    if (d != 0 && image_.memory.read32(d, 0) == 3u) mask |= 1u << slot;
                }
                command.cube_mask = mask;
                command.cube_valid = true;
            } catch (...) {
                command.cube_valid = false;  // the renderer reads it live, as before
                dd_hit_other_ = true;
            }
        }
        if (unique_textures_) rthread::plan_unique_textures(state, use, options, add);
        else rthread::plan_textures(state, use, options, add);
        rthread::plan_blocks(state, use, options, add);
        const auto& draw = state.last_draw;
        const auto desc = drawprep_desc(draw);
        const uint64_t index_bytes = draw.indexed ? uint64_t{draw.count} * drawprep::index_size(desc) : 0;
        const bool copy_indices = draw.indexed && draw.indices != 0 && index_bytes != 0 &&
                                  index_bytes <= (1u << 20);
        if (copy_indices) add(3, draw.indices, index_bytes);
        const bool index_planned = copy_indices && !live_snap_plan_.empty() &&
                                   live_snap_plan_.back().address == draw.indices &&
                                   live_snap_plan_.back().size >= index_bytes;
        const auto* indices = flush();
        drawprep::IndexRange range;
        // nxgen: indices served from the retained store (same bytes); the scan
        // result is memoised per (indices, count, type, base, generation)
        const bool gen_index = copy_indices && !index_planned && gen_index_hit_.bytes != nullptr &&
                               gen_index_hit_.address == draw.indices && gen_index_hit_.size >= index_bytes;
        // revA: a block no generation names (verify refill) is scanned, never memoised
        const bool gen_index_memo = gen_index && gen_index_hit_.gen != wgen::Store::kNoLabel;
        if (draw.indexed) {
            if (index_planned && indices) {
                range = rthread::scan_index_range(desc, indices);
            } else if (gen_index && !gen_index_memo) {
                range = rthread::scan_index_range(desc, gen_index_hit_.bytes);
            } else if (gen_index) {
                if (gen_scan_memo_.find(draw.indices, draw.count, desc.index_type, desc.offset,
                                        gen_index_hit_.gen, range)) {
                    ++gen_scan_hits_;
                } else {
                    range = rthread::scan_index_range(desc, gen_index_hit_.bytes);
                    gen_scan_memo_.put(draw.indices, draw.count, desc.index_type, desc.offset,
                                       gen_index_hit_.gen, range);
                    ++gen_scan_fills_;
                }
            } else if (draw.count != 0) {
                // not copied (too large / overflow): the range from live bytes,
                // as the renderer will read them
                dd_hit_other_ = true;
                try {
                    range = drawprep::read_indices(image_.memory, desc, live_snap_index_scratch_);
                } catch (...) {
                    range = {};
                }
            }
        } else {
            range = rthread::scan_index_range(desc, nullptr);
        }
        live_snap_plan_.clear();
        if (!use.inputs.empty()) {
            // stage 2e: how the renderer will read this draw's vertices
            // (drawn index range with NWIIU_VTX_RANGE, else whole buffers)
            const bool range_mode = options.vertex_ranges && !range.empty &&
                                    range.max_index - range.min_index < drawprep::max_range_vertices;
            live_vtx_mode_[range_mode ? 0 : (options.vertex_ranges ? 1 : 2)].fetch_add(
                1, std::memory_order_relaxed);
        }
        rthread::plan_vertices(state, use, options, range,
            [&](uint32_t kind, uint32_t address, uint64_t size) {
                if (size > live_snap_vtx_max_) {
                    dd_hit_other_ = true;
                    ++snap_batch_.skipped;
                    snap_batch_.skipped_bytes += size;
                    return;
                }
                add(kind, address, size);
            });
        flush();
    }

    // VERIFY with level 2: the stage 2c set again, into the shadow arena, with
    // its class per range (rthread::ReadCheck compares every renderer read).
    void live_shadow_capture(LiveCommand& command, const Gx2State& state) {
        const uint64_t ticket = live_ring_->submitted() + 1;
        const auto add = [&](uint32_t kind, uint32_t address, uint64_t size) -> const uint8_t* {
            if (address == 0 || size == 0) return nullptr;
            uint64_t offset = 0;
            uint8_t* to = live_shadow_->alloc(
                static_cast<size_t>(size), ticket,
                [this] { return live_ring_->completed(); },
                [this](uint64_t t) {
                    live_wait(t, rthread::kFenceSnap);
                    return true;
                },
                &offset);
            if (to == nullptr) return nullptr;
            try {
                image_.memory.read_bytes(address, std::span<uint8_t>(to, static_cast<size_t>(size)), 0);
            } catch (...) {
                return nullptr;
            }
            command.shadow.push_back({address, static_cast<uint32_t>(size), offset});
            command.shadow_kind.push_back(static_cast<uint8_t>(kind));
            return to;
        };
        live_snap_full(state, add, 8u << 20);
        // Render targets and scan/clear descriptors are also copied by
        // live_snap_capture. Include them in the independent shadow even
        // when no shader samples those targets as input textures.
        live_snap_descriptors(command.shadow, state, add);
    }

    // Guest thread: a surface operation that needs its result (or may write
    // guest memory). Runs on the render thread behind every queued event,
    // the guest waits (Cemu: finished when the GX2 call returns).
    // Stage 2b (NWIIU_RENDER_THREAD_SURF_ASYNC=1): copy / clear / depth copy
    // requests whose last answer for the same key was "handled" are queued
    // without the wait and answer "handled" at once; the descriptors travel
    // by value. If the render thread then does not handle one (a
    // misprediction) it runs the guest-RAM fallback itself, in queue order,
    // and the next request of that key is synchronous again.
    bool live_surface_request(const Gx2SurfaceOp& op) {
        if (op.kind == Gx2SurfaceOp::Kind::invalidate &&
            readback_policy_ == ReadbackPolicy::never) {
            return false;  // the hook would do nothing: no fence
        }
        if (live_ring_->failed()) live_rethrow();
        if (live_surf_async_ != 0 && live_predictor_.take_new_mispredicts()) {
            // The render thread already ran the fallback in order; drain so
            // the guest also sees its guest-RAM result from here on.
            live_wait(live_ring_->submitted(), rthread::kFenceSurface);
            static int logged = 0;
            if (logged++ < 16) {
                std::fprintf(stderr, "RT-SURF mispredict total=%llu: drained, key back to sync\n",
                             static_cast<unsigned long long>(live_predictor_.mispredicts()));
            }
        }
        // After draining any mispredicted fallback, omit only invalidates
        // that cannot request GPU data. GX2 still tracks texture invalidation.
        if (op.kind == Gx2SurfaceOp::Kind::invalidate &&
            !readback_request_possible(readback_policy_, op.mode, op.b)) {
            return false;
        }
        std::array<Gx2DescriptorCopy, 2> descriptors{};
        uint64_t key = 0;
        if (op.kind != Gx2SurfaceOp::Kind::invalidate && op.kind != Gx2SurfaceOp::Kind::query) {
            const auto sizes = gx2_surface_op_descriptor_sizes(op);
            const std::array<uint32_t, 2> addresses{op.a, op.b};
            bool captured = true;
            for (size_t i = 0; i < 2; ++i) {
                if (sizes[i] == 0 || addresses[i] == 0) continue;
                descriptors[i].address = addresses[i];
                descriptors[i].size = sizes[i];
                try {
                    image_.memory.read_bytes(
                        addresses[i], std::span<uint8_t>(descriptors[i].bytes.data(), sizes[i]), 0);
                } catch (...) {
                    descriptors[i] = {};
                    captured = false;
                }
            }
            if (captured) {
                // This hook only decides whether guest memory needs a fill.
                // The following clear event still runs in order. Never train
                // the descriptor predictor here: its key excludes the color.
                if (live_surf_async_ && live_snap_ &&
                    clear_has_no_ram_fallback(op, descriptors[0])) {
                    live_clear_no_fill_.fetch_add(1, std::memory_order_relaxed);
                    return true;
                }
                // pmfix: content key, no descriptor addresses (a display-list
                // replayed GX2CopySurface passes moving replay-block copies).
                std::array<uint8_t, 2 * Gx2DescriptorCopy::kMaxBytes> bytes{};
                std::memcpy(bytes.data(), descriptors[0].bytes.data(), descriptors[0].size);
                std::memcpy(bytes.data() + descriptors[0].size, descriptors[1].bytes.data(),
                            descriptors[1].size);
                key = rthread::surface_op_key(static_cast<uint32_t>(op.kind), op.mode,
                                              op.sub_resource_args, descriptors[0].size != 0,
                                              descriptors[1].size != 0, bytes.data(),
                                              descriptors[0].size + descriptors[1].size);
            }
        }
        // The prediction key ORs mip and slice. Keep subresource conversions
        // synchronous so one layer cannot train the predictor for another mip.
        if (op.kind == Gx2SurfaceOp::Kind::copy_depth && op.sub_resource_args) key = 0;
        const bool kind_async = live_surf_async_ >= 2 ||
                                (live_surf_async_ == 1 && op.kind == Gx2SurfaceOp::Kind::clear);
        uint32_t streak = 0;
        const bool queue_async = op.kind == Gx2SurfaceOp::Kind::query ||
                                 (kind_async && key != 0 && live_predictor_.predict_handled(key, streak));
        // nxtitle NWIIU_DD_SURFACE_TRUST: GPU-only once handled `trust` times in a row
        const bool trusted = queue_async &&
            ddfast::surface_trusted(dd_surface_trust_, streak, op.kind == Gx2SurfaceOp::Kind::query);
        LiveCommand& command = live_ring_->begin();
        command.gen_epoch = gen_map_ != nullptr ? gen_map_->now() : ~0u;  // nxgen
        command.surface = true;
        command.target_count = 0;
        command.so_inline = false;  // yarn2
        command.so_check.reset();
        command.surface_async = queue_async;
        command.surface_trusted = trusted;
        command.surface_key = key;
        command.descriptors = descriptors;
        command.verified = false;
        command.op = op;
        const uint64_t ticket = live_ring_->commit();
        if (auto* ra = ra_kick_.load(std::memory_order_acquire)) ra->kick();  // nxresolve1
        if (delta_prof_) delta_prof_->other();  // nxdelta: a surface op ends the delta sequence
        if (queue_async) {
            // ddfast: a queued surface op may write guest RAM on the render thread (fallback / query result)
            if (trusted) dd_trusted_n_.fetch_add(1, std::memory_order_relaxed);
            else dd_note(op.kind == Gx2SurfaceOp::Kind::query ? ddfast::kQuery : ddfast::kSurface, ticket);
            live_surface_async_n_.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        live_wait(ticket, rthread::kFenceSurface);
        return live_surface_result_.load(std::memory_order_acquire);
    }

    // Render thread: one surface request from the ring.
    void live_execute_surface(LiveCommand& command) {
        const bool has_copies = command.descriptors[0].size != 0 || command.descriptors[1].size != 0;
        desc_overlay_ = has_copies ? &command.descriptors : nullptr;
        bool handled = false;
        try {
            handled = surface_hook(command.op);
        } catch (...) {
            desc_overlay_ = nullptr;
            throw;
        }
        desc_overlay_ = nullptr;
        if (command.op.kind == Gx2SurfaceOp::Kind::query) {
            // A retired ring slot must never retain a writer until slot reuse.
            command.op.query.reset();
            return;
        }
        const size_t kind = static_cast<size_t>(command.op.kind) & 3;
        live_surface_n_[kind].fetch_add(1, std::memory_order_relaxed);
        if (handled) live_surface_yes_[kind].fetch_add(1, std::memory_order_relaxed);
        const bool mispredict = command.surface_key != 0 &&
            live_predictor_.resolve(command.surface_key, command.surface_async, handled);
        if (!command.surface_async) {
            live_surface_result_.store(handled, std::memory_order_release);
            return;
        }
        if (mispredict) {
            static int logged = 0;
            if (logged++ < 32) {
                std::fprintf(stderr,
                             "RT-SURF mispredict kind=%u a=%08X b=%08X sub=%08X key=%016llX swap=%llu: "
                             "guest-RAM fallback on the render thread\n",
                             static_cast<unsigned>(command.op.kind), command.op.a, command.op.b,
                             command.op.sub_resource_args,
                             static_cast<unsigned long long>(command.surface_key),
                             static_cast<unsigned long long>(swap_count_));
            }
            if (command.surface_trusted) {
                // nxtitle: a DrawDone may already have returned past this request;
                // the next DrawDone drains (dd_fence) so the guest sees the fallback.
                dd_trusted_mispredicts_.fetch_add(1, std::memory_order_release);
                static int trusted_logged = 0;
                if (trusted_logged++ < 16)
                    std::fprintf(stderr, "DD-SURFACE-TRUST mispredict kind=%u key=%016llX swap=%llu: late "
                                         "guest-RAM fallback, key back to sync\n",
                                 static_cast<unsigned>(command.op.kind),
                                 static_cast<unsigned long long>(command.surface_key),
                                 static_cast<unsigned long long>(swap_count_));
            }
            gx2_.apply_surface_fallback(command.op, command.descriptors);
        }
    }

    // Render (SDL main) thread: execute queued commands until interrupted
    // (the machine's main-thread wait predicate may have changed) or the
    // timeout passes with nothing queued.
    void live_service(int timeout_us) {
        timeout_us = service_tail_hold_card(timeout_us);
        if (!tail_hold_now()) timeout_us = service_boot_card(timeout_us);
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::microseconds(timeout_us);
        for (;;) {
            LiveCommand* command = live_ring_->peek();
            if (command == nullptr) {
                if (live_ring_->wait_work(deadline) !=
                    rthread::Ring<LiveCommand>::Wake::work) {
                    return;
                }
                continue;
            }
            live_ring_->take();  // ddcemu NWIIU_DD_FAST=3: dequeued (a DrawDone may return now)
            if (ra_pending_) ra_start();
            // nxresolve1: a barrier command runs whole under the baton (the helper waits in front of it)
            const uint64_t ra_ticket = live_ring_->completed() + 1;
            std::optional<RaLock> ra_lock;
            if (ra_ != nullptr) {
                if (!ra_ahead(*command)) {
                    ra_lock.emplace(*this);
                } else if (so_batch_mode_ != 0) {  // a pending stream-out read makes it a barrier (unless resolved)
                    ra_lock.emplace(*this);
                    if (ra_->resolved() >= ra_ticket || !ra_so_pending(*command)) ra_lock.reset();
                }
            }
            const auto start = std::chrono::steady_clock::now();
            const timeline::Tag tag = timeline::enabled() ?
                timeline::Tag{swap_count_ + 1, live_ring_->completed() + 1} : timeline::Tag{};
            std::optional<timeline::Scope> trace_scope;
            if (timeline::enabled()) {
                trace_scope.emplace(tag);
                if ((tag.ticket & 127) == 0) timeline::log("consume", tag);
            }
            bool swap = false;
            if (!live_ring_->failed()) {
                try {
                    if (command->surface) {
                        if (!so_batch_.empty()) so_flush(sobatch::NonDraw);
                        if (ra_lock) ra_bind(nullptr, nullptr);
                        live_execute_surface(*command);
                    } else {
                        const Gx2State& cstate = dstate_take(*command);  // nxdelta1 (word off: command->state)
                        const rthread::SnapView view(
                            command->snaps.data(), command->snaps.size(),
                            live_snap_ ? live_snap_->base() : nullptr, &live_snap_sorted_,
                            command->targets.data(), command->target_count);
                        const rthread::SnapView shadow(
                            command->shadow.data(), command->shadow.size(),
                            live_shadow_ ? live_shadow_->base() : nullptr, &live_shadow_sorted_);
                        const bool checked = live_shadow_ && command->verified && !shadow.empty();
#if defined(NWIIU_PLATFORM_SWITCH)
                        if (nxlive_mode_ != nx::live::Mode::off) nxlive_check(*command);
#endif
                        if (command->verified) {
                            live_audit_.live_mask = 0;
                            if (checked) {
                                for (const auto& r : command->snaps)
                                    live_audit_.compare_copy(shadow, r, live_snap_->base());
                                for (uint32_t t = 0; t < command->target_count; ++t)
                                    live_audit_.compare_copy(shadow, command->targets[t], live_snap_->base());
                            }
                            const auto now_hash = live_ranges_hash(
                                cstate, view.empty() ? nullptr : &view,
                                checked ? &shadow : nullptr, &live_audit_);
                            ++live_verify_draws_;
                            for (size_t i = 0; i < now_hash.size(); ++i) {
                                if (now_hash[i] == command->verify[i]) continue;
                                ++live_verify_bad_[i];
                                if (live_audit_.live_mask & (1u << i)) ++live_verify_live_[i];
                            }
                        }
                        // stage 2d VERIFY: compare every actual read with the shadow
                        if (checked) {
                            live_check_.begin(&shadow, command->shadow_kind.data());
                            mem_.check(&live_check_);
                        }
                        swap = command->event == Gx2Event::swap_scan_buffers;
                        if (ra_ == nullptr) {  // nxresolve1: with the helper, S1 state is set per command by ra_bind
                            stream_cache_.set_gen_epoch(command->gen_epoch);  // nxgen
                            shader_memo_.set_gen_epoch(command->gen_epoch);  // nxL1
                        }
                        current_live_ = command;
                        current_live_state_ = &cstate;
                        current_view_ = &view;
                        current_ticket_ = live_ring_->completed() + 1;
                        mem_.overlay(&view);
                        if (ra_lock) ra_bind(command, &view);
                        if (cpprof::on()) {
                            cpprof::prof().event(cpprof::EvIntake, static_cast<uint64_t>(
                                std::chrono::duration_cast<std::chrono::nanoseconds>(
                                    std::chrono::steady_clock::now() - start).count()));
                        }
                        execute(command->event, cstate, nullptr);
                        // nxsync NWIIU_RT_DELAY_US (diag, rig only): a slower render thread per draw, to model
                        // the Switch's render/guest ratio on a fast host (Ryujinx rig: take waits ~0)
                        if (rt_delay_us_ != 0 && command->event == Gx2Event::draw) {
                            const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(rt_delay_us_);
                            while (std::chrono::steady_clock::now() < until) rthread::cpu_relax();
                        }
                        mem_.overlay(nullptr);
                        current_live_ = nullptr;
                        current_live_state_ = nullptr;
                        current_view_ = nullptr;
                        if (checked) {
                            mem_.check(nullptr);
                            live_check_.end();
                        }
                    }
                } catch (...) {
                    current_live_ = nullptr;
                    current_live_state_ = nullptr;
                    current_view_ = nullptr;
                    so_batch_reset();
                    so_hoisted_.clear();
                    mem_.overlay(nullptr);
                    mem_.check(nullptr);
                    if (live_check_.active()) live_check_.end();
                    {
                        std::lock_guard lock(async_mutex_);
                        async_error_ = std::current_exception();
                    }
                    live_ring_->fail();
                }
            }
            {
                const uint64_t busy = static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now() - start).count());
                ++live_commands_;
                live_busy_ns_ += busy;
                live_busy_total_ns_.fetch_add(busy, std::memory_order_relaxed);  // csgpu FTR
                live_cmds_total_.fetch_add(1, std::memory_order_relaxed);
            }
            // Consume before releasing the ring slot. Frames queued ahead
            // cannot contribute to the previous 300-swap reporting window.
            if (swap && live_snap_) {
                const auto& stats = command->snapshot_stats;
                for (size_t i = 0; i < stats.bytes.size(); ++i) {
                    snap_totals_.bytes[i] += stats.bytes[i];
                    snap_totals_.ranges[i] += stats.ranges[i];
                }
                snap_totals_.ns += stats.ns;
                snap_totals_.narrowed += stats.narrowed;
                snap_totals_.unplanned += stats.unplanned;
                snap_totals_.skipped += stats.skipped;
                snap_totals_.skipped_bytes += stats.skipped_bytes;
            }
            if (timeline::enabled() && (swap || (tag.ticket & 127) == 0))
                timeline::log(swap ? "presentReturn" : "complete", tag, live_busy_ns_);
            // yoshidraw NWIIU_SO_BATCH: the guest never sees a completed command
            // whose stream-out records are still pending (Idle rule).
            // sogpu NWIIU_SO_GUEST_SYNC: a guest access to a pending target asked for a flush.
            if (sobatch::flush_before_complete(!so_batch_.empty(), live_ring_->submitted(),
                                               live_ring_->completed(), live_ring_->waiting_ticket()) ||
                (!so_batch_.empty() && so_flush_req_.load(std::memory_order_seq_cst) &&
                 so_flush_req_.exchange(false, std::memory_order_seq_cst))) {
                std::optional<RaLock> so_lock;  // nxresolve1: so_batch_ / memory / stream cache are S1-visible
                if (ra_ != nullptr) so_lock.emplace(*this);
                try {
                    so_flush(sobatch::Idle);
                } catch (...) {
                    so_batch_reset();
                }
            }
            if (ra_ != nullptr) {  // nxresolve1: every ticket is resolved (or ran here) before it completes
                if (ra_lock) {
                    ra_->mark(ra_ticket);
                    ++ra_->counters().pass;
                    ra_lock.reset();
                } else if (ra_->resolved() < ra_ticket) {
                    RaLock lock(*this);
                    if (ra_->resolved() < ra_ticket) ra_->mark(ra_ticket);
                }
            }
            live_ring_->complete();
            if (ra_ != nullptr) ra_->kick();
            if (swap && ++live_swaps_ % 300 == 0) {
                std::optional<RaLock> stats_lock;  // nxresolve1: the reports read S1 state
                if (ra_ != nullptr) stats_lock.emplace(*this);
                live_stats();
            }
            // wwhd5 NWIIU_RENDER_THREAD_YIELD: a pending interrupt (the guest
            // budget finished, or a main-thread wait predicate changed) ends
            // this service call now; the queued rest stays in order for the
            // next call instead of keeping the guest host thread idle.
            if (live_yield_ && live_ring_->take_interrupt()) return;
        }
    }

    void live_stats() {
        // nxrender: where uniform block words came from (captured span / bulk live / per-word live / per-word overlay)
        std::fprintf(stderr, "UNI-UPLOAD swap=%llu kw/f span=%.1f bulk=%.1f word_live=%.1f word_overlay=%.1f\n",
                     static_cast<unsigned long long>(swap_count_), uni_up_words_[0] / 300e3,
                     uni_up_words_[1] / 300e3, uni_up_words_[2] / 300e3, uni_up_words_[3] / 300e3);
        uni_up_words_ = {};
        const auto ring = live_ring_->stats();
        std::string fences;
        for (int kind = 0; kind < rthread::kFenceKinds; ++kind) {
            const uint64_t n = live_fence_n_[static_cast<size_t>(kind)].exchange(0);
            const uint64_t ns = live_fence_ns_[static_cast<size_t>(kind)].exchange(0);
            char text[96];
            std::snprintf(text, sizeof text, " %s=%.1f/%.2fms",
                          rthread::fence_name(kind), n / 300.0, ns / 300.0 / 1e6);
            fences += text;
        }
        // surface requests per frame by kind, and how many the GPU handled
        // (stage 2b: a handled copy / clear needs no guest-RAM fallback).
        static constexpr std::array<const char*, 4> kSurfaceNames{
            "invalidate", "copy", "clear", "copy_depth"};
        fences += " surface_kinds(n/handled per frame):";
        for (size_t kind = 0; kind < kSurfaceNames.size(); ++kind) {
            char text[96];
            std::snprintf(text, sizeof text, " %s=%.1f/%.1f", kSurfaceNames[kind],
                          live_surface_n_[kind].exchange(0) / 300.0,
                          live_surface_yes_[kind].exchange(0) / 300.0);
            fences += text;
        }
        {
            char text[96];
            std::snprintf(text, sizeof text, " surf_async=%.1f mispredict_total=%llu clear_no_fill=%.1f",
                          live_surface_async_n_.exchange(0) / 300.0,
                          static_cast<unsigned long long>(live_predictor_.mispredicts()),
                          live_clear_no_fill_.exchange(0) / 300.0);
            fences += text;
        }
        if (live_snap_) {
            const auto totals = std::exchange(snap_totals_, {});
            // stage 2c copies per frame: KB per class, vertex buffers left
            // live for size, ranges that did not fit the arena (total)
            static constexpr std::array<const char*, 5> kSnapNames{
                "texdesc", "sampler", "ublock", "index", "vertex"};
            fences += " snap_kb(per frame):";
            for (size_t i = 0; i < kSnapNames.size(); ++i) {
                char text[64];
                std::snprintf(text, sizeof text, " %s=%.1f", kSnapNames[i],
                              totals.bytes[i] / 300.0 / 1024.0);
                fences += text;
            }
            char text[320], timing[40] = "disabled";
            if (!snap_clock_off_)
                std::snprintf(timing, sizeof timing, "%.3f", totals.ns / 300.0 / 1e6);
            std::snprintf(text, sizeof text,
                          " copy_ms=%s vtx_live=%.1f/%.1fKB overflow_total=%llu ranges(per frame):",
                          timing,
                          totals.skipped / 300.0,
                          totals.skipped_bytes / 300.0 / 1024.0,
                          static_cast<unsigned long long>(live_snap_overflow_.load()));
            fences += text;
            for (size_t i = 0; i < kSnapNames.size(); ++i) {
                std::snprintf(text, sizeof text, " %s=%.0f", kSnapNames[i],
                              totals.ranges[i] / 300.0);
                fences += text;
            }
            if (live_snap_level_ >= 2) {
                // stage 2d: draws planned from a published DrawUse vs copied
                // as stage 2c (pair not yet translated / software path), uses
                // whose content key no longer matched at execute (total)
                const uint64_t narrowed = totals.narrowed;
                const uint64_t unplanned = totals.unplanned;
                std::snprintf(text, sizeof text,
                              " planned=%.1f%% unplanned=%.1f use_stale_total=%llu uses=%zu",
                              narrowed + unplanned == 0
                                  ? 0.0
                                  : 100.0 * static_cast<double>(narrowed) /
                                        static_cast<double>(narrowed + unplanned),
                              unplanned / 300.0,
                              static_cast<unsigned long long>(live_use_stale_.load()),
                              live_uses_.size());
                fences += text;
                std::snprintf(text, sizeof text, " vtx_draws(range/whole/off)=%.0f/%.0f/%.0f",
                              live_vtx_mode_[0].exchange(0) / 300.0,
                              live_vtx_mode_[1].exchange(0) / 300.0,
                              live_vtx_mode_[2].exchange(0) / 300.0);
                fences += text;
            }
            if (live_desc_) {
                // stage 2e: descriptor uses per frame served by a shared slot
                // (hit), a new slot (fill / rewrite = same address, new bytes)
                // or the stage 2d copy (miss); addresses mapped
                std::snprintf(text, sizeof text,
                              " desc(hit/fill/rewrite/miss per frame)=%.0f/%.1f/%.1f/%.1f desc_mapped=%llu",
                              live_desc_n_[0].exchange(0) / 300.0,
                              live_desc_n_[1].exchange(0) / 300.0,
                              live_desc_n_[2].exchange(0) / 300.0,
                              live_desc_n_[3].exchange(0) / 300.0,
                              static_cast<unsigned long long>(live_desc_mapped_.load()));
                fences += text;
            }
        }
        std::string verify;
        if (live_shadow_) {
            // stage 2d: per class, draws where a renderer read returned bytes
            // other than the record-time bytes (bad) and draws where a read of
            // a by-reference range was not served by the copies (cover_miss)
            char text[96];
            std::snprintf(text, sizeof text, " read_check draws=%llu reads=%llu bad:",
                          static_cast<unsigned long long>(live_check_.draws()),
                          static_cast<unsigned long long>(live_check_.checked()));
            verify += text;
            for (size_t i = 0; i < kLiveVerifyNames.size(); ++i) {
                std::snprintf(text, sizeof text, " %s=%llu", kLiveVerifyNames[i],
                              static_cast<unsigned long long>(live_check_.bad(i)));
                verify += text;
            }
            verify += " cover_miss:";
            for (size_t i = 0; i < kLiveVerifyNames.size(); ++i) {
                std::snprintf(text, sizeof text, " %s=%llu", kLiveVerifyNames[i],
                              static_cast<unsigned long long>(live_check_.miss(i)));
                verify += text;
            }
            std::snprintf(text, sizeof text, " first_bad=%08X", live_check_.first_bad_address());
            verify += text;
            // stage 2e: what the renderer actually read of the copied classes
            verify += " read_kb(per frame):";
            for (size_t i = 0; i < kLiveVerifyNames.size(); ++i) {
                std::snprintf(text, sizeof text, " %s=%.1f", kLiveVerifyNames[i],
                              live_check_.read_bytes(i) / 300.0 / 1024.0);
                verify += text;
            }
            live_check_.reset_counts();
            std::snprintf(text, sizeof text, " copies=%llu changed=%llu outside=%llu live_diffs:",
                          static_cast<unsigned long long>(live_audit_.compared),
                          static_cast<unsigned long long>(live_audit_.changed),
                          static_cast<unsigned long long>(live_audit_.outside));
            verify += text;
            for (size_t i = 0; i < kLiveVerifyNames.size(); ++i) {
                std::snprintf(text, sizeof text, " %s=%llu", kLiveVerifyNames[i],
                              static_cast<unsigned long long>(live_verify_live_[i]));
                verify += text;
            }
            live_verify_live_ = {};
            live_audit_ = {};
            // the stage 2c whole-range hash below is an upper bound once the
            // copies are narrowed (unread bytes the guest rewrote count too)
            verify += " |";
        }
        if (live_verify_) {
            char text[64];
            std::snprintf(text, sizeof text, " verify_draws=%llu bad:",
                          static_cast<unsigned long long>(live_verify_draws_));
            verify += text;
            for (size_t i = 0; i < live_verify_bad_.size(); ++i) {
                std::snprintf(text, sizeof text, " %s=%llu", kLiveVerifyNames[i],
                              static_cast<unsigned long long>(live_verify_bad_[i]));
                verify += text;
            }
            live_verify_draws_ = 0;
            live_verify_bad_ = {};
        }
        if (ra_ != nullptr) ra_window();  // nxresolve1, before RT-STATS resets the window's commands / busy time
        if (resolve_prof_)  // nxresolve0: reads the window's commands / busy time before RT-STATS resets them
            framelog::print("%s\n", resolve_prof_->window(swap_count_, live_commands_, live_busy_ns_,
                                                          resolveprof::thread_cpu_ns()).c_str());
        // per frame over the last 300 swaps: commands, render-thread busy
        // time, fence waits as count/ms; ring totals since start.
        framelog::print("RT-STATS swap=%llu cmds=%.0f busy_ms=%.2f fences(n/ms per frame):%s "
                     "depth_max=%llu full=%llu parks_guest=%llu parks_render=%llu%s\n",
                     static_cast<unsigned long long>(swap_count_),
                     std::exchange(live_commands_, 0) / 300.0, live_busy_ns_ / 300.0 / 1e6,
                     fences.c_str(), static_cast<unsigned long long>(ring.max_depth),
                     static_cast<unsigned long long>(ring.full_waits),
                     static_cast<unsigned long long>(ring.producer_parks),
                     static_cast<unsigned long long>(ring.consumer_parks),
                     verify.c_str());
        live_busy_ns_ = 0;
        live_ring_->reset_max_depth();
        thr_census_window();
        rd32_census_window();
        if (snapspan::on()) {  // nxsnapspan: "sspan:" every 300 swaps
            const auto now = snapspan::snapshot();
            framelog::print("%s\n", snapspan::line(swap_count_, swap_count_ - sspan_swap_, now, sspan_prev_).c_str());
            sspan_prev_ = now;
            sspan_swap_ = swap_count_;
        }
    }
    snapspan::Snapshot sspan_prev_{};
    uint64_t sspan_swap_{};

    // nxsnapspan step 0: "rd32:" (NWIIU_NX_READ32_CENSUS), render thread, every 300 swaps (the first window counts
    // from process start: the totals start at zero).
    void rd32_census_window() {
        if (!rd32census::on()) return;
        rd32census::flush_this_thread();
        const auto now = rd32census::snapshot();
        framelog::print("%s\n", rd32census::line(swap_count_, swap_count_ - rd32_swap_, now, rd32_prev_).c_str());
        rd32_prev_ = now;
        rd32_swap_ = swap_count_;
    }
    rd32census::Snapshot rd32_prev_{};
    uint64_t rd32_swap_{};

    // nxsync28: "thr:" (NWIIU_NX_THREAD_CPU) and "blk:" (NWIIU_NX_BLOCK_CENSUS), render thread, every 300 swaps.
    // The first call only takes the baseline.
    void thr_census_window() {
        if (!thrcensus::cpu_on() && !thrcensus::block_on() && !tpcensus::on()) return;
        if (thrcensus::t_role == thrcensus::kNone) thrcensus::set_role(thrcensus::kRender);
        thrcensus::beat(true);
        const auto now = thrcensus::snapshot();
        const auto tp_now = tpcensus::snapshot();
        const uint64_t wall = thrcensus::wall_ns();
        if (thr_wall_ != 0) {
            const uint64_t frames = swap_count_ - thr_swap_;
            if (thrcensus::cpu_on())
                framelog::print("%s\n",
                                thrcensus::thr_line(swap_count_, frames, wall - thr_wall_, now, thr_prev_).c_str());
            if (thrcensus::block_on())
                framelog::print("%s\n", thrcensus::blk_line(swap_count_, frames, now, thr_prev_).c_str());
            if (tpcensus::on())  // nxswhd49 NWIIU_NX_TP_CENSUS
                framelog::print("%s\n", tpcensus::line(swap_count_, frames, tp_now, tp_prev_, tp_anchor()).c_str());
        }
        tp_prev_ = tp_now;
        thr_prev_ = now;
        thr_wall_ = wall;
        thr_swap_ = swap_count_;
    }
    thrcensus::Snapshot thr_prev_{};
    uint64_t thr_wall_{}, thr_swap_{};
    tpcensus::Snapshot tp_prev_{};
    static uint64_t tp_anchor() {
#if defined(__SWITCH__)
        return reinterpret_cast<uint64_t>(&tpcensus::nwii_tpc_sample);
#else
        return 0;
#endif
    }

    std::unique_ptr<resolveprof::Profile> resolve_prof_;  // nxresolve0: null = word off
    // nxresolve1 NWIIU_NX_RESOLVE_AHEAD=1|verify: null = word off (or refused). Everything below is render thread /
    // baton owned except ra_kick_ and ra_main_cpu_ (guest thread).
    std::unique_ptr<resolve::Coordinator> ra_;
    resolve::Mode ra_mode_{resolve::Mode::off};
    bool ra_pending_{};  // the word is on: ra_start() at the first live_service
    bool ra_held_{};     // the render thread holds the baton (barrier command)
    const LiveCommand* ra_s1_live_{};
    std::vector<rthread::SnapView::Sorted> ra_snap_sorted_;  // the helper's SnapView scratch
    std::vector<Resolved> ra_slots_;
    Resolved ra_redo_, ra_verify_;
    // nxresolves2 NWIIU_NX_RESOLVE_S2: config (set in ra_start before the helper), per-slot parts, counters (helper
    // h_ fields under the baton, render r_ fields render thread only), the span memo of the draw stage 2 runs, and
    // the profile clock marks (render thread).
    resolve::S2Config s2_{};
    std::vector<S2Slot> ra_s2_slots_;
    mutable resolve::S2Counters s2k_;
    const resolve::SpanMemo* s2_memo_{};
    uint64_t s2_t_tex_{}, s2_t_uni_{};
    std::thread ra_thread_;
    std::atomic<resolve::Coordinator*> ra_kick_{nullptr};
    std::atomic<uint64_t> ra_main_cpu_{0};
    // NWIIU_NX_RESOLVE_TEST (tests only): 1 first = stage 2 waits for the helper, 2 never = no helper thread,
    // 3 slow = the helper sleeps before each draw, 4 scramble = the helper corrupts its result (negative control),
    // 5 race = stage 2 reads S1 state without the baton (TSan negative control), 6 nosopend = "first" with pending
    // stream-out reads resolved ahead (negative control).
    uint8_t ra_test_{};
    uint64_t ra_prev_render_ns_{}, ra_prev_main_ns_{};
    // nxdelta step 0 (draw_delta.h): guest thread, in ring order; null = word off
    std::unique_ptr<drawdelta::Profile> delta_prof_;
    uint64_t delta_swaps_{};
    // nxdelta1 (draw_delta_state.h): encoder = guest thread (in ring order), shadow = render thread
    dstate::Mode dstate_mode_{dstate::Mode::off};
    bool dstate_fault_{};
    std::unique_ptr<dstate::StateEncoder> dstate_enc_;
    std::unique_ptr<Gx2State> dstate_shadow_;
    uint64_t dstate_swaps_{};
    std::atomic<uint64_t> dstate_checked_{0}, dstate_bad_{0};
    const Gx2State* current_live_state_{};  // render thread: the state current_live_ executes (shadow or slot)
    // The state a queued command executes: the render shadow under word 1 for the command being consumed.
    const Gx2State* live_state_of(const LiveCommand* c) const {
        if (c == nullptr) return nullptr;
        return dstate_mode_ == dstate::Mode::on && c == current_live_ && current_live_state_ != nullptr ? current_live_state_
                                                                                                    : &c->state;
    }
    // Render thread, in ticket order, once per non-surface command: apply its chunks to the shadow.
    const Gx2State& dstate_take(LiveCommand& command) {
        if (dstate_mode_ == dstate::Mode::off) return command.state;
        dstate::apply_state(*dstate_shadow_, command.dstate, command.dstate_refs);
        if (dstate_mode_ == dstate::Mode::on) return *dstate_shadow_;
        dstate_checked_.fetch_add(1, std::memory_order_relaxed);
        if (!(*dstate_shadow_ == command.state)) {
            const uint64_t bad = dstate_bad_.fetch_add(1, std::memory_order_relaxed);
            if (bad < 16) {
                const auto* a = reinterpret_cast<const uint8_t*>(dstate_shadow_.get());
                const auto* b = reinterpret_cast<const uint8_t*>(&command.state);
                size_t chunk = 0;
                while (chunk < dstate::StatePlan::kChunks && dstate::chunk_equal(dstate::state_plan(), chunk, a, b)) ++chunk;
                std::fprintf(stderr, "dstate-mismatch ticket=%llu event=%u chunk=%zu\n",
                             static_cast<unsigned long long>(live_ring_->completed() + 1),
                             static_cast<unsigned>(command.event), chunk);
            }
            *dstate_shadow_ = command.state;  // resync (value copy)
        }
        return command.state;
    }
    // nxrswview NWIIU_NX_RSW_VIEW=1|verify (rsw_view.h): a GPU-backed texture with a non-identity component map is
    // bound through a swizzled view and its rsw[] word stays identity (right for folded and unfolded shaders).
    void rsw_bind(std::array<uint32_t, kLatteRtCompMapSlots>& maps, uint32_t slot, WiiUGpu::Texture& texture) {
        if (slot >= maps.size()) return;
        if (!rsw_choice_) {
            const auto* pack = nxpak::global();  // opened with the device
            const char* word = std::getenv("NWIIU_NX_RSW_VIEW");
            rsw_choice_ = rsw::decide(word, pack != nullptr && nxpak::pack_rsw_fold(*pack));
            if (rsw_choice_->apply || rsw_choice_->count || rsw_choice_->note)
                std::fprintf(stderr, "nxrswview: NWIIU_NX_RSW_VIEW=%s apply=%d%s%s\n", word ? word : "(unset)",
                             rsw_choice_->apply ? 1 : 0, rsw_choice_->note ? ": " : "",
                             rsw_choice_->note ? rsw_choice_->note : "");
        }
        const uint32_t map = maps[slot];
        if (rsw_choice_->count) rsw_stats_.bind(map);
        if (!rsw_choice_->apply || map == rsw::kIdentity) return;
        if (SDL_GPUTexture* view = gpu_->swizzled(texture.handle, map)) {
            if (rsw_choice_->verify && gpu_->swizzled_map(texture.handle, view) != map) ++rsw_stats_.bad;
            texture.handle = view;
            maps[slot] = kLatteCompMapIdentity;
        } else {
            ++rsw_stats_.bad;  // out of descriptors: the uniform keeps the map (wrong under a folded shader)
        }
    }
    void rsw_swap() {
        if (!rsw_choice_ || !rsw_choice_->count || ++rsw_swaps_ % 300 != 0) return;
        std::fprintf(stderr, "%s\n", rsw_stats_.take_line(rsw_swaps_, 300).c_str());
    }
    std::optional<rsw::Choice> rsw_choice_;
    rsw::Stats rsw_stats_;
    uint64_t rsw_swaps_{};
    void delta_note(Gx2Event event, const Gx2State& state) {
        if (event != Gx2Event::draw) {
            delta_prof_->other();
            if (event == Gx2Event::swap_scan_buffers && ++delta_swaps_ % 300 == 0)
                std::fprintf(stderr, "%s\n",
                             drawdelta::Profile::format(delta_prof_->take(), delta_swaps_, 300.0,
                                                        delta_prof_->verify()).c_str());
            return;
        }
        delta_prof_->draw(state, [this](uint32_t address, uint32_t size, uint8_t* out) {
            if (const uint8_t* p = image_.memory.flat_span(address, size)) {
                std::memcpy(out, p, size);
                return true;
            }
            try {
                image_.memory.read_bytes(address, std::span<uint8_t>(out, size), 0);
            } catch (...) {
                return false;
            }
            return true;
        });
    }
    bool live_{};
    bool live_serial_{};
    bool live_verify_{};
    // ddfast (dd_fast.h): guest-thread state
    int dd_mode_{};
    bool dd_so_sync_{};  // ddcemu NWIIU_DD_SO_SYNC
    bool dd_swap_{};     // gx2async NWIIU_DD_SWAP
    bool dd_pipe_{};     // nxsync NWIIU_DD_PIPE
    uint32_t rt_delay_us_{};  // nxsync NWIIU_RT_DELAY_US (diag)
    uint64_t dd_ring_full_n_{}, dd_ring_full_ns_{};  // nxsync: guest waits on a full ring
    uint64_t dd_swap_base_{}, dd_swap_last_now_{~uint64_t{0}};
    uint64_t dd_prev_swap_ticket_{}, dd_swap_calls_{}, dd_swap_overlap_{}, dd_swap_inflight_{};
    ddfast::Tracker dd_tracker_;
    uint32_t dd_surface_trust_{};                        // nxtitle NWIIU_DD_SURFACE_TRUST (0 off)
    std::atomic<uint64_t> dd_trusted_n_{};               // trusted requests queued (per DD-FAST line)
    std::atomic<uint64_t> dd_trusted_mispredicts_{};     // render thread: trusted request not handled
    uint64_t dd_trusted_seen_{};                         // guest thread: mispredicts already drained
    ddfast::Stats dd_stats_;
    bool dd_hit_so_{}, dd_hit_other_{};
#if defined(NWIIU_PLATFORM_SWITCH)
    // nxlive NWIIU_NX_LIVE_READ (nx/live_read.h)
    nx::live::Mode nxlive_mode_{nx::live::Mode::off};
    uint32_t nxlive_kinds_mask_{nx::live::kDefaultOnKinds};
    nx::live::FrameClock nxlive_clock_;                     // guest thread
    std::atomic<uint32_t> nxlive_dd_{}, nxlive_swap_{};     // guest -> render: DrawDone / swap counts
    std::array<std::atomic<uint64_t>, nx::live::kKinds> nxlive_skip_{}, nxlive_skip_bytes_{};  // on: ranges not copied
    nx::live::Stats nxlive_stats_;                          // render thread
    // nxlive2: generation gate (gen mode) + NWIIU_NX_LIVE_COST counters
    nx::live::GenGate nxlive_gate_;
    nx::live::CopyCost nxlive_cost_;
    bool nxlive_cost_on_{};
    uint64_t nxcopy_swaps_{};                               // guest thread
    std::atomic<uint64_t> nxlive_late_{};                   // render thread -> nxlive line
    struct NxCopyTimer {
        uint64_t* sink;
        std::chrono::steady_clock::time_point start{};
        explicit NxCopyTimer(uint64_t* s) : sink(s) {
            if (sink) start = std::chrono::steady_clock::now();
        }
        ~NxCopyTimer() {
            if (sink)
                *sink += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                   std::chrono::steady_clock::now() - start).count());
        }
    };
    uint64_t nxlive_swaps_{};                               // render thread
    std::vector<uint8_t> nxlive_scratch_;                   // render thread
    static void nxlive_set_kind(LiveCommand& command, size_t index, uint32_t kind) {
        if (command.nxlive_kinds.size() <= index) command.nxlive_kinds.resize(index + 1, nx::live::kUnknown);
        command.nxlive_kinds[index] = static_cast<uint8_t>(kind);
    }
    // Render thread, at the start of a queued command: compare its captured ranges with live guest memory.
    void nxlive_check(const LiveCommand& command) {
        const uint8_t* base = live_snap_ ? live_snap_->base() : nullptr;
        const uint32_t dd_now = nxlive_dd_.load(std::memory_order_relaxed);
        const uint32_t swap_now = nxlive_swap_.load(std::memory_order_relaxed);
        nxlive_stats_.command();
        bool differ = false;
        const auto one = [&](const rthread::SnapRange& r, uint32_t kind) {
            if (base == nullptr || r.size == 0) return;
            const uint8_t* live = image_.memory.flat_span(r.address, r.size);
            if (live == nullptr) {
                if (nxlive_scratch_.size() < r.size) nxlive_scratch_.resize(r.size);
                try {
                    image_.memory.read_bytes(r.address, std::span<uint8_t>(nxlive_scratch_.data(), r.size), 0);
                } catch (...) {
                    nxlive_stats_.unreadable(kind);
                    return;
                }
                live = nxlive_scratch_.data();
            }
            const nx::live::Diff d = nx::live::compare(base + r.offset, live, r.size);
            differ |= !d.same;
            nxlive_stats_.note(kind, r.address, r.size, d, command.nxlive_at, dd_now, swap_now);
        };
        if (nxlive_mode_ == nx::live::Mode::verify) {  // on: no compare (timing runs), counters only
            for (size_t i = 0; i < command.snaps.size(); ++i)
                one(command.snaps[i], i < command.nxlive_kinds.size() ? command.nxlive_kinds[i] : nx::live::kUnknown);
            for (uint32_t t = 0; t < command.target_count; ++t) one(command.targets[t], nx::live::kTarget);
        }
        if (nxlive_mode_ == nx::live::Mode::gen) {  // nxlive2: written between capture and now = a late write
            for (const auto& r : command.nxlive_skips) {
                if (!nx::live::GenGate::late(r, gen_map_->range_gen(r.address, r.size))) continue;
                nxlive_gate_.mark_range_bytes(r.address, r.size);  // keep its copy from now on
                nxlive_cost_.note_late(r.kind);
                nxlive_late_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        if (differ && command.event == Gx2Event::draw) nxlive_stats_.draw_differs();
        if (command.event != Gx2Event::swap_scan_buffers || ++nxlive_swaps_ % 300 != 0) return;
        std::array<uint64_t, nx::live::kKinds> sk{}, skb{};
        for (int k = 0; k < nx::live::kKinds; ++k) {
            sk[k] = nxlive_skip_[k].exchange(0, std::memory_order_relaxed);
            skb[k] = nxlive_skip_bytes_[k].exchange(0, std::memory_order_relaxed);
        }
        char text[2048];
        nxlive_stats_.line(text, sizeof text, nxlive_swaps_, 300, nxlive_mode_, nxlive_kinds_mask_, sk, skb);
        std::fprintf(stderr, "%s\n", text);
        if (nxlive_mode_ == nx::live::Mode::gen)
            std::fprintf(stderr, "nxlive-gen: swap=%llu late=%llu hot_marks=%llu drawdones=%u\n",
                         static_cast<unsigned long long>(nxlive_swaps_),
                         static_cast<unsigned long long>(nxlive_late_.exchange(0, std::memory_order_relaxed)),
                         static_cast<unsigned long long>(nxlive_gate_.marks()), nxlive_gate_.drawdones());
        for (int i = 0; i < nxlive_stats_.samples(); ++i) {
            nxlive_stats_.sample_line(text, sizeof text, i);
            std::fprintf(stderr, "%s\n", text);
        }
        nxlive_stats_.reset();
    }
#endif
    uint64_t dd_swaps_{}, dd_swap_ns_prev_{}, dd_total_ns_prev_{};
    std::array<std::atomic<uint64_t>, rthread::kFenceKinds> live_fence_cum_ns_{};
    bool live_yield_{};  // wwhd5 NWIIU_RENDER_THREAD_YIELD
    std::unique_ptr<rthread::Ring<LiveCommand>> live_ring_;
    const LiveCommand* current_live_{};        // render thread only
    std::atomic<bool> live_surface_result_{};
    uint32_t live_surf_async_{};
    rthread::SurfacePredictor live_predictor_;
    std::atomic<uint64_t> live_surface_async_n_{};
    std::atomic<uint64_t> live_clear_no_fill_{};
    const std::array<Gx2DescriptorCopy, 2>* desc_overlay_{};  // render thread only
    std::array<std::atomic<uint64_t>, rthread::kFenceKinds> live_fence_n_{};
    std::array<std::atomic<uint64_t>, 4> live_surface_n_{};
    std::array<std::atomic<uint64_t>, 4> live_surface_yes_{};
    std::array<std::atomic<uint64_t>, rthread::kFenceKinds> live_fence_ns_{};
    alignas(128) uint64_t live_busy_ns_{}, live_swaps_{}, live_commands_{};  // render thread only
    // csgpu NWIIU_FRAME_TRACE: monotonic totals for the per-frame FTR line
    std::atomic<uint64_t> live_busy_total_ns_{}, live_cmds_total_{}, live_fence_total_ns_{};
    uint64_t last_swap_ns_{};
    uint64_t ftr_busy_{}, ftr_cmds_{}, ftr_fence_{};
    // stage 2c (NWIIU_RENDER_THREAD_SNAP=1): arena of by-value draw inputs
    // (allocated by the guest thread, read by the render thread).
    std::unique_ptr<rthread::SnapArena> live_snap_;
    // nxgen (write_gen.h, NWIIU_NX_GEN / NWIIU_NX_GEN_VERIFY): write generations
    wgen::Config gen_cfg_{};
    wgen::Map* gen_map_{};
    bool gen_tex_on_{};
    bool nx_shader_bulk_{};  // nxF3a NWIIU_NX_SHADER_BULK
    // nxdrawpkt NWIIU_NX_DRAW_PACKET=1|verify (draw_packet.h; render thread only, mode read at construction)
    drawpkt::Mode pkt_mode_{drawpkt::parse_mode(std::getenv("NWIIU_NX_DRAW_PACKET"))};
    // nxtexkey NWIIU_NX_TEX_BYTEKEY=0|1|verify (draw_packet.h; tex slot byte key + sampled-depth outcomes)
    drawpkt::ByteKey pkt_bytekey_{drawpkt::parse_bytekey(std::getenv("NWIIU_NX_TEX_BYTEKEY"))};
    // nxpktcache NWIIU_NX_PKT_STABLE (draw_packet.h; the site part lives in Gx2Runtime)
    uint8_t pkt_stable_{drawpkt::parse_stable(std::getenv("NWIIU_NX_PKT_STABLE"))};
    PktTexProbe* pkt_probe_{};
    struct PktPayload {
        // slot 1, shader
        bool s1{};
        uint32_t vs{}, ps{}, fs{}, cube{};
        uint64_t content{};
        const LatteTranslation* translation{};
        drawprep::ShaderMemo::Handle h{};
        // slot 2, textures (vertex slots 0-31, pixel slots 32-63)
        std::vector<PktTex> tex;
        // slot 3, geometry (the PREP-DRAW lookup)
        drawpkt::GeomEntry<prepdraw::Table<PrepRecord>::Entry> geom;
        // slot 4, pipeline (consumed by WiiUGpu::graphics_pipeline)
        drawpkt::PipeEntry<WiiUGpu::PipelineKey, SDL_GPUGraphicsPipeline> pipe;
        // nxdrawalloc (Table::set_recycle): PktPayload{} in value, the three buffers emptied with their capacity.
        void reset_keep() {
            auto t = std::move(tex);
            auto image = std::move(geom.image);
            auto spans = std::move(geom.spans);
            *this = PktPayload{};
            t.clear();
            image.clear();
            spans.clear();
            tex = std::move(t);
            geom.image = std::move(image);
            geom.spans = std::move(spans);
        }
    };
    drawpkt::Table<PktPayload> pkt_table_;
    drawpkt::Table<PktPayload>::Entry* pkt_cur_{};   // stage 1: shader + geometry slots
    drawpkt::Table<PktPayload>::Entry* pkt2_cur_{};  // stage 2: texture + pipeline slots (word off: = pkt_cur_)
    drawpkt::Table<PktPayload> pkt2_table_;           // nxresolve1 with the helper: stage 2's own table
    std::vector<uint64_t> pkt_geom_scratch_;  // slot 3 input image of the current draw
    // nxdrawalloc NWIIU_NX_RENDER_ARENA=1 (render_arena.h; render thread only, read at construction)
    bool rarena_on_{rarena::on()};
    drawpkt::GeomReuse pkt_geom_reuse_;
    rarena::BufPool<uint8_t> rarena_stream_bufs_{64, size_t{256} << 10};
    std::vector<uint32_t> rarena_legacy_indices_;
    std::vector<int> rarena_triangles_;
    uint64_t rarena_last_swap_{}, rarena_last_locks_{}, rarena_last_news_{}, rarena_last_recycled_{},
        rarena_last_recycle_drop_{};
    void rarena_report() {
        auto& c = rarena::counters();
        c.recycled += pkt_table_.recycled() - rarena_last_recycled_;
        c.recycle_dropped += pkt_table_.recycle_dropped() - rarena_last_recycle_drop_;
        rarena_last_recycled_ = pkt_table_.recycled();
        rarena_last_recycle_drop_ = pkt_table_.recycle_dropped();
        std::fputs(rarena::report(swap_count_, static_cast<double>(swap_count_ - rarena_last_swap_),
                                  rarena_last_locks_, rarena_last_news_)
                       .c_str(),
                   stderr);
        rarena_last_swap_ = swap_count_;
    }
    drawpkt::Stats pkt_stats_, pkt_last_;
    uint64_t pkt_last_swap_{};
    std::unique_ptr<wgen::Store> gen_store_;            // guest thread only
    wgen::ScanMemo<drawprep::IndexRange> gen_scan_memo_;  // guest thread only
    struct GenIndexHit {
        uint32_t address{}, size{}, gen{};
        const uint8_t* bytes{};
    } gen_index_hit_{};                                 // guest thread only
    uint64_t gen_completed_{}, gen_scan_hits_{}, gen_scan_fills_{}, gen_swaps_{};  // guest thread only
    capcensus::Census capcensus_;  // guest thread only (NWIIU_NX_CAP_CENSUS)
    uint64_t capcensus_swaps_{};   // guest thread only
    std::array<uint64_t, wgen::kSources> gen_bumps_prev_{};  // guest thread only
    std::array<uint64_t, wgen::kInvModeMask + 1> gen_inv_prev_{};  // guest thread only (nxgen2)
    std::array<std::array<uint64_t, 4>, wgen::kKinds> gen_prev_{};  // guest thread only
    std::array<std::array<uint64_t, wgen::kSources + 1>, wgen::kKinds> gen_who_{};  // guest thread only (nxL1 diag)
    wgen::KindCounters gen_guest_;   // guest side (ublock / index / vertex)
    wgen::KindCounters gen_render_;  // render side (tex / span)
    std::vector<rthread::SnapView::Sorted> live_snap_sorted_;  // render thread only
    uint32_t live_snap_vtx_max_{1u << 20};
    bool snap_clock_off_{}, snap_batch_ranges_{};
    alignas(128) SnapshotBatch snap_batch_{};  // guest thread only
#if defined(__APPLE__)
    uint64_t snap_elapsed_ticks_{};
    mach_timebase_info_data_t snap_timebase_{};
    bool live_snap_ticks_{};
#endif
    alignas(128) SnapshotBatch snap_totals_{};  // render thread only
    std::atomic<uint64_t> live_snap_overflow_{};
    // stage 2e (NWIIU_RENDER_THREAD_SNAP_DESC=1): guest thread only
    bool unique_textures_{};
    std::unique_ptr<rthread::DescCache> live_desc_;
    std::unique_ptr<SnapTargets> snap_targets_;  // guest thread (NWIIU_NX_SNAP_TARGETS)
    bool snap_targets_verify_{};
    uint32_t snap_targets_frames_{};
    std::array<std::atomic<uint64_t>, 4> live_desc_n_{};  // hit, fill, rewrite, miss
    std::atomic<uint64_t> live_desc_mapped_{};
    // narrowed draws by vertex read: drawn range, whole buffer (range empty /
    // pathological), whole buffer (VTX_RANGE off)
    std::array<std::atomic<uint64_t>, 3> live_vtx_mode_{};
    // stage 2d (NWIIU_RENDER_THREAD_SNAP=2)
    uint32_t live_snap_level_{};
    rthread::UseTable live_uses_;               // render thread publishes, guest reads
    struct LiveUseSeen { uint64_t content{}; bool full{}; bool published{}; uint32_t flips{}; };
    // NWIIU_SNAP_FLIP_FULL=<n> (yoshiperf 2026-12-21, default 0 = off): a shader address triple whose program
    // content changed n times (shared fetch-shader / material scratch) is published as a full-copy plan.
    uint32_t live_snap_flip_full_{};
    std::unordered_map<rthread::UseTable::Key, LiveUseSeen, rthread::UseTable::KeyHash>
        live_use_seen_;                         // render thread only
    // nxrdiet "use": last-hit cache in front of live_use_seen_ (node pointers are stable; nothing is ever erased).
    struct UseHint { rthread::UseTable::Key key{}; LiveUseSeen* seen{}; };
    std::array<UseHint, 256> live_use_hints_{};
    unsigned diet_{0};
    bool diet_cube_{false}, diet_array_{false}, diet_atest_{false};
    std::vector<LivePlanned> live_snap_plan_;   // guest thread only
    std::atomic<uint64_t> live_use_stale_{};
    std::vector<uint32_t> live_snap_index_scratch_;  // guest thread only
    std::unique_ptr<rthread::SnapArena> live_shadow_;  // VERIFY read check
    std::vector<rthread::SnapView::Sorted> live_shadow_sorted_;  // render thread only
    rthread::ReadCheck live_check_;             // render thread only
    uint64_t live_verify_draws_{};             // render thread only
    std::array<uint64_t, 5> live_verify_bad_{}, live_verify_live_{};
    rthread::SnapshotAudit live_audit_{};

    ExecutionImage& image_;
    CafeRuntime& cafe_;
    Gx2Runtime& gx2_;
    SdlGamePadDisplay gamepad_display_;
    SdlInputControls input_controls_;
    // all renderer guest reads go through mem_ (live in sync mode,
    // the command's snapshot in async mode).
    RenderMemory mem_{image_.memory};
    RenderMemory ra_mem_{image_.memory};  // nxresolve1: stage 1's view of guest memory with the helper on
    bool async_{};
    uint64_t event_pump_ms_{};
    uint32_t async_frames_{2};
    std::mutex async_mutex_;
    std::condition_variable async_cv_;
    std::condition_variable async_done_cv_;
    std::deque<std::unique_ptr<AsyncCommand>> async_queue_;
    bool async_wake_{};
    uint64_t async_swaps_queued_{};
    uint64_t async_swaps_done_{};
    std::atomic<uint64_t> async_commands_{};
    std::exception_ptr async_error_;
    std::set<TextureKey, KeyLess> async_known_textures_;    // guest thread only
    std::set<std::pair<uint32_t, uint32_t>, KeyLess> async_capture_reported_;
    std::atomic<uint64_t> async_texture_copies_{}; // written by guest thread
    std::atomic<uint64_t> async_snapshot_bytes_{};
    std::atomic<uint64_t> async_guest_wait_us_{};
    std::atomic<uint64_t> async_render_us_{};
    std::atomic<bool> async_software_used_{};
    std::atomic<uint64_t> async_texture_bytes_{};
    std::set<TextureKey, KeyLess> async_software_keys_; // guarded by async_mutex_
    // Generic FPS counter: window title once a second (NWIIU_TITLE_FPS=0 off),
    // same line on stderr every 5 s.
    void fps_tick(uint32_t swap) {
        static const char* off = NWII_CACHED_GETENV("NWIIU_TITLE_FPS");
        static const char* base_env = NWII_CACHED_GETENV("NWIIU_WINDOW_TITLE");
        const uint64_t now = SDL_GetTicks();
        if (fps_last_ == 0) {
            fps_last_ = now;
            fps_log_ = now;
            return;
        }
        // pmasync: per-frame time spikes (NWIIU_FRAME_TIMES=1, logging only).
        static const int frame_times =
            framecost::frame_times_mode(NWII_CACHED_GETENV("NWIIU_FRAME_TIMES"));
        hostpc::on_swap(swap);  // cshotspot NWIIU_HOSTPC_SAMPLE (off: one cached bool)
        // cscombo3 NWIIU_GPU_TIME: frame tags + GT / GPU-TIME-WIN lines
        if (const int gt = gputime::mode(); gt != 0) gputime::on_swap(swap, gt);
        oplog::set_swap(swap);  // heapscan NWIIU_HEAP_OPLOG frame tag (one relaxed store)
        if ((swap & 63u) == 0 && oplog::on()) oplog::flush();
        if (frame_times != 0) {
            const uint64_t ns = SDL_GetTicksNS();
            if (frame_prev_ns_ != 0) {
                const double ms = static_cast<double>(ns - frame_prev_ns_) / 1e6;
                ++frame_n_;
                if (frame_times == 2) framelog::print("FT swap=%u ms=%.2f\n", swap, ms);
                frame_max_ms_ = std::max(frame_max_ms_, ms);
                frame_gt50_ += ms > 50.0;
                frame_gt100_ += ms > 100.0;
                // csgpu NWIIU_FRAME_TRACE=<lo>-<hi>: one FTR line per frame in range
                static uint32_t tr_lo = 0, tr_hi = 0;
                static const bool tr = gpuenc::parse_range(
                    NWII_CACHED_GETENV("NWIIU_FRAME_TRACE"), tr_lo, tr_hi);
                const bool trace = tr && swap >= tr_lo && swap <= tr_hi;
                std::string cost;
                if (framecost::on()) cost = framecost::take_and_reset();
                if (ms > 50.0) {
                    if (framecost::on()) {
                        framelog::print("FRAME-SPIKE swap=%u ms=%.1f cost %s\n", swap,
                                     ms, cost.c_str());
                    } else {
                        framelog::print("FRAME-SPIKE swap=%u ms=%.1f\n", swap,
                                     ms);
                    }
                }
                if (tr) {
                    const uint64_t busy = live_busy_total_ns_.load(std::memory_order_relaxed);
                    const uint64_t cmds = live_cmds_total_.load(std::memory_order_relaxed);
                    const uint64_t fence = live_fence_total_ns_.load(std::memory_order_relaxed);
                    if (trace)
                        framelog::print("FTR swap=%u ms=%.2f rt_busy=%.2f rt_cmds=%llu gwait=%.2f "
                                     "swap_ms=%.2f %s\n",
                                     swap, ms, (busy - ftr_busy_) / 1e6,
                                     static_cast<unsigned long long>(cmds - ftr_cmds_),
                                     (fence - ftr_fence_) / 1e6, last_swap_ns_ / 1e6,
                                     cost.c_str());
                    ftr_busy_ = busy;
                    ftr_cmds_ = cmds;
                    ftr_fence_ = fence;
                }
                // cscemu NWIIU_FRAME_COST=2: steady-state window averages
                if (framecost::window_on() && framecost::window().full()) {
                    framelog::print("%s\n", framecost::window().report(swap).c_str());
                    framecost::window().clear();
                }
            }
            frame_prev_ns_ = ns;
        }
        ++fps_frames_;
        if (now - fps_last_ < 1000) {
            return;
        }
        const double seconds = (now - fps_last_) / 1000.0;
        const double fps = fps_frames_ / seconds;
        std::string line_str = wintitle::with_fps(wintitle::base(base_env), fps, swap);
        if (savestate::enabled()) {
            const std::string status = savestate::status_text();
            if (!status.empty()) line_str += " | " + status;
        }
        const char* line = line_str.c_str();
        if ((off == nullptr || off[0] != '0') && window_ != nullptr) {
            SDL_SetWindowTitle(window_, line);
        }
        if (now - fps_log_ >= 5000) {
            framelog::print("FPS %s\n", line);
            if (frame_n_ != 0) {
                framelog::print("FRAMETIMES frames=%llu gt50=%llu gt100=%llu "
                             "max_ms=%.1f\n",
                             static_cast<unsigned long long>(frame_n_),
                             static_cast<unsigned long long>(frame_gt50_),
                             static_cast<unsigned long long>(frame_gt100_),
                             frame_max_ms_);
            }
            if (snapshot_async()) {
                const double window = (now - fps_log_) / 1000.0;
                framelog::print("ASYNC-STATS cmds=%llu snapshot=%.1f MB/s guest_wait=%.0f "
                    "ms/s render_busy=%.0f ms/s misses=%llu tex_copies=%llu "
                    "tex=%.1f MB/s software_path=%d\n",
                    static_cast<unsigned long long>(async_commands_.load()),
                    async_snapshot_bytes_.exchange(0) / 1048576.0 / window,
                    async_guest_wait_us_.exchange(0) / 1000.0 / window,
                    async_render_us_.exchange(0) / 1000.0 / window,
                    static_cast<unsigned long long>(mem_.misses()),
                    static_cast<unsigned long long>(async_texture_copies_.load()),
                    async_texture_bytes_.exchange(0) / 1048576.0 / window,
                    async_software_used_.load() ? 1 : 0);
            }
            fps_log_ = now;
        }
        fps_frames_ = 0;
        fps_last_ = now;
    }
    uint64_t fps_last_{}, fps_log_{};
    uint64_t frame_prev_ns_{}, frame_n_{}, frame_gt50_{}, frame_gt100_{};
    double frame_max_ms_{};
    uint32_t fps_frames_{};
    MacPlayActivity play_activity_;
    SDL_Window* window_{};
    SDL_Renderer* renderer_{};
    SDL_AudioStream* audio_{};
    audioout::Meter audio_meter_{audioout::effective_cushion_ms(  // nxaudiofix: no cushion under the device clock
        audioout::parse_cushion_ms(NWII_CACHED_GETENV("NWIIU_AUDIO_CUSHION_MS")),
        audiopace::parse(NWII_CACHED_GETENV("NWIIU_AUDIO_DEVICE_CLOCK"), nullptr, nullptr).on)};
    bool audio_stats_ = false;
    float audio_ratio_ = 1.0f;
    std::vector<int16_t> audio_silence_;
    const int audio_buffer_ms_{static_cast<int>(std::min<size_t>(100,
        envparse::count_at_least(std::getenv("NWIIU_AUDIO_BUFFER_MS"), 0, 0)))};
    const bool audio_queue_trace_{envparse::flag(std::getenv("NWIIU_AUDIO_QUEUE_TRACE"))};
    bool audio_priming_{};
    bool audio_muted_{};
    std::string audio_experiment_mode_;
    std::unique_ptr<WiiUGpu> gpu_;
    std::unique_ptr<shcache::PrewarmJob> prewarm_job_;
    progress::Overlay progress_overlay_{progress::async_overlay_enabled()};
    WiiUGpu::Texture gpu_null_texture_;
    HintedMap<drawpkt::CountedMap<std::map<TargetKey, WiiUGpu::Texture, KeyLess>>> gpu_targets_;  // nxdrawpkt: counts inserts
    HintedMap<drawpkt::CountedMap<std::map<TextureKey, WiiUGpu::Texture, KeyLess>>> gpu_textures_;  // nxdrawpkt: counts erases
    HintedMap<std::map<TextureKey, uint64_t, KeyLess>> gpu_texture_used_;  // swap of last use (tex_budget_sweep)
    uint64_t tex_budget_evicted_{};
    std::map<TextureKey, GuestMips, KeyLess> guest_mips_;
    std::map<TextureKey, BcNative, KeyLess> bc_native_;  // cscemu NWIIU_TEX_BC_NATIVE
    uint64_t bc_native_count_{};
    std::map<std::tuple<TextureKey, uint32_t, uint32_t, uint32_t>, WiiUGpu::Texture, KeyLess> gpu_cube_textures_;
    // Content signatures of guest textures (render thread / sync mode) and
    // the guest thread's own view in async mode.
    HintedMap<std::map<TextureKey, TextureSignatureState, KeyLess>> gpu_texture_sigs_;
    // textfix2: content signatures of the layered (cube / 2D array) uploads
    HintedMap<std::map<TextureKey, TextureSignatureState, KeyLess>> gpu_layered_sigs_;
    std::unique_ptr<TextureSampleMemo> live_tex_memo_{
        tex_sig_fast_sample() && prep_gate("NWIIU_TEX_LIVE_MEMO")
            ? std::make_unique<TextureSampleMemo>() : nullptr};
    // csplazapre NWIIU_TEX_PRELOAD state (main thread; the pool is below).
    std::map<TextureKey, uint64_t, KeyLess> tex_preload_seen_;   // announced, not yet used/adopted
    drawpkt::CountedMap<std::map<TextureKey, TexPreloadAdopted, KeyLess>> tex_preload_adopted_;  // preloaded, not yet sampled
    uint64_t tex_preload_adopted_bytes_{};              // texpre-fix: their decoded bytes
    uint64_t tex_preload_queued_raw_{};                 // texpre-fix: raw snapshots in the pool
    std::vector<uint8_t> tex_preload_verify_buf_;
    texpreload::UnlistedCache tex_preload_unlisted_;    // texpre: failed the list check lately
    std::deque<TexPreloadJob> tex_preload_ready_;
    texpreload::Stats tex_preload_stats_, tex_preload_logged_;
    std::map<TextureKey, uint32_t, KeyLess> movie_tex_serials_;  // last tagged serial uploaded
    std::map<TextureKey, TextureSignatureState, KeyLess> async_guest_sigs_;
    std::map<TextureKey, TextureSampleSignature, KeyLess> async_sample_sigs_;
    const AsyncCommand* current_async_{};
    // NWIIU_RT_DIRECT_SAMPLE=1: sample live render targets on the GPU
    // (gx2_rt_sample.h). Default off until validated on more scenes/titles.
    bool rt_direct_sample_{rt_direct_sample_enabled(
        NWII_CACHED_GETENV("NWIIU_RT_DIRECT_SAMPLE"))};
    // tphd-perf NWIIU_RT_SNAPSHOT_GPU=1 (default off): the cpu_snapshot of an
    // RGBA8 scale-1 target is a GPU copy (gx2_rt_sample.h rt_snapshot_gpu_exact).
    bool rt_snapshot_gpu_on_{rt_snapshot_gpu_enabled(
        NWII_CACHED_GETENV("NWIIU_RT_SNAPSHOT_GPU"))};
    uint64_t rt_snapshot_gpu_copies_{}, rt_snapshot_cpu_copies_{};
    // NWIIU_TEX_REVALIDATE=0 opts out (perf A/B).
    bool texture_revalidate_{[] {
        const char* value = NWII_CACHED_GETENV("NWIIU_TEX_REVALIDATE");
        return value == nullptr || std::string_view(value) != "0";
    }()};
    // NWIIU_SURFACE_CACHE=1 (default off): surface state machine
    // (gx2_surface_cache.h) decides which GPU surface backs a sample.
    SurfaceCache surface_cache_;
    // NWIIU_RT_FORMATS=1 (default off): real colour-target formats + MRT.
    // NWIIU_SAMPLER_STATE=1 (default off): GX2 sampler words per slot.
    bool rt_formats_on_{rt_direct_sample_enabled(
        NWII_CACHED_GETENV("NWIIU_RT_FORMATS"))};
    bool sampler_state_on_{rt_direct_sample_enabled(
        NWII_CACHED_GETENV("NWIIU_SAMPLER_STATE"))};
    // NWIIU_GPU_COPY=1: GX2CopySurface / clears of GPU-resident surfaces stay
    // on the GPU (gx2_surface_copy.h). Needs the surface cache bookkeeping,
    // which is always maintained.
    bool gpu_copy_on_{gpu_copy_enabled(NWII_CACHED_GETENV("NWIIU_GPU_COPY"))};
    // NWIIU_RT_READBACK=never|invalidate|always (default never).
    ReadbackPolicy readback_policy_{
        parse_readback_policy(NWII_CACHED_GETENV("NWIIU_RT_READBACK"))};
    bool surface_cache_on_{rt_direct_sample_enabled(
        NWII_CACHED_GETENV("NWIIU_SURFACE_CACHE"))};
    HintedMap<std::map<TargetKey, WiiUGpu::Texture, KeyLess>> gpu_sample_copies_;
    HintedMap<std::map<TargetKey, Target, KeyLess>> targets_;
    std::map<TextureKey, SDL_Texture*, KeyLess> textures_;
    // csshaderlist task 4: translations are immutable once built and shared between
    // this map and the content memo (a memo hit shares, it does not deep-copy).
    using SharedTranslation = std::shared_ptr<const LatteTranslation>;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t, uint64_t>, SharedTranslation>
        shader_translations_;
    uint64_t current_shader_hash_{};
    std::array<uint64_t, 4> uni_up_words_{};  // nxrender UNI-UPLOAD counters (render thread)
    const bool uniform_bulk_{drawmemo::parse_on(std::getenv("NWIIU_UNIFORM_BULK"))};  // nxrender
    // nxrender R4 NWIIU_SHADER_DRAW_MEMO (draw_memo.h)
    const bool shader_draw_memo_on_{drawmemo::parse_on(std::getenv("NWIIU_SHADER_DRAW_MEMO"))};
    drawmemo::ShaderDrawMemo<const LatteTranslation*> shader_draw_memo_;
    uint64_t shader_memo_gen_{};
    // pmrender2 B gates (default off, gate off = legacy path bit for bit).
    static bool prep_gate(const char* name) {
        const char* v = std::getenv(name);
        return v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0');
    }
    bool shader_memo_on_{prep_gate("NWIIU_SHADER_MEMO")};
    bool vtx_range_on_{prep_gate("NWIIU_VTX_RANGE")};
    bool vtx_cache_on_{prep_gate("NWIIU_VTX_CACHE")};
    // pmspeed3: span-hash stream signatures, zero-copy, shared per swap.
    bool vtx_cache_fast_on_{prep_gate("NWIIU_VTX_CACHE_FAST")};
    // pmgmem: cache hit / miss streams reference the cache entry (no copies).
    bool prep_index_view_on_{prep_gate("NWIIU_PREP_INDEX_VIEW")};
    bool vtx_view_on_{prep_gate("NWIIU_VTX_VIEW")};
    static bool tex_sig_fast_sample() {
        static const bool on = prep_gate("NWIIU_TEX_SIG_FAST");
        return on;
    }
    drawprep::ShaderMemo shader_memo_;
    std::array<uint64_t, 2> gen_fetch_prev_{};  // nxF3a: guest thread
    drawcensus::Census census_;
    bool census_on_{drawcensus::Census::env_enabled(std::getenv("NWIIU_DRAW_RUN_CENSUS"))};
    drawprep::StreamCache stream_cache_;
    std::unordered_map<uint64_t, StreamOutKernel> so_kernels_;
    // socpu NWIIU_SO_CPU=1 (CPU result lands) / =2 (verify against the GPU path)
    int so_cpu_mode_{socpu::parse_mode(std::getenv("NWIIU_SO_CPU"))};
    int so_spirv_mode_{sospirv::parse_mode(std::getenv("NWIIU_SO_SPIRV_LAZY"))};
    sospirv::Stats so_spirv_stats_;
    struct SoCpuStats {
        uint64_t jobs{}, vertices{}, ns{}, total_ns{}, gpu_jobs{}, refused_jobs{}, partial_jobs{};
        uint64_t kernels_ok{}, kernels_rejected{};  // cumulative
    } so_cpu_stats_;
    struct SoCpuVerify {
        uint32_t vs{};
        uint64_t jobs{}, words{}, diff{}, zero_sign{};
        uint32_t max_ulp{}, first_vertex{}, first_offset{}, gpu{}, cpu{};
    };
    std::map<uint64_t, SoCpuVerify> so_cpu_verify_;
    // yarn2 NWIIU_SO_FAST (=1 on, =2 verify against the legacy CPU job) + NWIIU_SO_SPEC (=1 on, =2 verify)
    int so_fast_mode_{socpu::parse_mode(std::getenv("NWIIU_SO_FAST"))};
    int so_spec_mode_{socpu::parse_spec_mode(std::getenv("NWIIU_SO_SPEC"))};
    struct SoFastEntry { uint64_t fp_vs{}, fp_fs{}, swap{}, key{}; };
    std::map<std::pair<uint32_t, uint32_t>, SoFastEntry, KeyLess> so_fast_memo_;
    uint64_t so_fast_seen_inv_{};
    struct SoYarnStats {
        uint64_t key_hits{}, key_misses{}, key_mismatch{}, fast_jobs{}, fast_words{}, fast_diff{};
        uint64_t ph_key_ns{}, ph_in_ns{}, ph_uni_ns{}, ph_land_ns{};
        uint64_t spec_jobs{}, spec_built{}, spec_generic{}, ops_generic{}, ops_run{}, slots_generic{}, slots_run{};
        uint64_t verify_words{}, verify_diff{}, verify_refused{};
        uint64_t inline_seen{}, inline_words{}, inline_diff{}, inline_checked{};
        uint64_t gather_jobs{}, gather_reads{}, gather_diff{};  // nxsofast
    } so_yarn_;
    // nxsofast NWIIU_SO_GATHER_ONCE: 1 (default) one bulk copy per attribute buffer, 0 per slot, 2 verify
    int so_gather_mode_{[] {
        const char* v = std::getenv("NWIIU_SO_GATHER_ONCE");
        if (v == nullptr || v[0] == '\0') return 1;
        return v[0] == '0' ? 0 : (v[0] == '2' ? 2 : 1);
    }()};
    std::vector<drawprep::SoSlot> so_gather_slots_;
    std::vector<drawprep::SoBuffer> so_gather_bufs_;
    drawprep::SoGatherScratch so_gather_scratch_;
    SoPlanes so_planes_;
    std::vector<uint32_t> so_uni_, so_scalars_, so_fast_out_;
    uint64_t so_spike_ns_{};  // monotonic stream-out ns on the render thread (SPIKE so=)
    std::set<std::string> so_notes_;
    uint64_t so_draws_{};
    uint32_t so_traced_{};
    int so_batch_mode_{sobatch::parse_mode(std::getenv("NWIIU_SO_BATCH"))};
    // NWIIU_RFG_SOJOB (renderer_fake_gpu_test only): every 5th draw (by draw_count) acts as a stream-out draw: a
    // barrier for the resolve helper that queues a job writing 64 bytes of the first vertex buffer seen, so later
    // draws read a pending record (read flush) like Yoshi's stream-out draws; flush records = a fixed pattern.
    bool so_test_{std::getenv("NWIIU_RFG_SOJOB") != nullptr};
    uint32_t so_test_addr_{};
    uint32_t so_test_flushes_{};
    static bool so_test_marks(const Gx2State& s) { return s.draw_count % 5 == 0; }
    void so_test_draw(const Gx2State& state) {
        if (so_test_addr_ == 0) {
            for (const auto& ab : state.attribute_buffers)
                if (ab.valid && ab.size >= 64) {
                    so_test_addr_ = ab.address;
                    break;
                }
        }
        if (so_test_addr_ == 0 || !so_test_marks(state)) return;
        sobatch::Job job;
        job.write_count = 1;
        job.writes[0] = {so_test_addr_, 64u, so_batch_.reserve_out(16), 64u};
        job.ticket = current_ticket_;
        so_batch_.add(std::move(job));
    }
    sobatch::Batch so_batch_;
    sobatch::Stats so_stats_;
    size_t so_hoist_depth_{sobatch::parse_hoist(std::getenv("NWIIU_SO_HOIST"))};
    // yoshidraw2 NWIIU_SO_GPU=1: GPU-resident stream-out (so_batch.h plan_gather).
    bool so_gpu_on_{sobatch::parse_gpu(std::getenv("NWIIU_SO_GPU"))};
    bool so_gpu_draws_{sobatch::parse_gpu_draws(std::getenv("NWIIU_SO_GPU"))};
    bool so_batch_gpu_{};  // the pending batch's jobs went to the GPU side
    bool so_gpu_draw_{};   // this draw may read pending records through gathers
    std::deque<uint64_t> so_hoisted_;  // tickets whose stream-out is already queued
    std::vector<rthread::SnapView::Sorted> so_hoist_sorted_;
    std::vector<sobatch::Range> so_hoist_reads_;
    const rthread::SnapView* current_view_{};  // render thread only
    uint64_t current_ticket_{};
    // sogpu (so_guest.h): guest CPU access to stream-out targets.
    // NWIIU_SO_GUEST_SYNC=1 waits for pending records; NWIIU_SO_AUDIT=1 counts/logs.
    const bool so_guest_sync_{soguest::parse_sync(std::getenv("NWIIU_SO_GUEST_SYNC"))};
    const bool so_audit_{soguest::parse_sync(std::getenv("NWIIU_SO_AUDIT"))};
    bool so_watch_on_{};                       // guest watch installed
    soguest::Targets so_targets_;              // guest thread only
    soguest::Stats so_guest_stats_;            // guest thread only
    uint32_t so_guest_logged_{};
    uint64_t so_guest_swap_{};                 // guest thread
    std::map<uint32_t, std::array<uint64_t, 2>> so_guest_pcs_;  // guest thread: pc -> {accesses, pending}
    std::thread::id so_guest_tid_{};
    bool so_in_record_{};                      // guest thread: inside live_record
    std::atomic<uint64_t> so_pending_min_{0};  // render: ticket of the oldest pending job
    std::atomic<bool> so_flush_req_{false};    // guest -> render: flush before the next completion
    uint64_t so_audit_hash_{0xcbf29ce484222325ull}, so_audit_jobs_{}, so_audit_bytes_{};  // render thread
    std::pair<uint64_t, uint64_t> so_audit_jobs_window_{
        [] {
            const char* v = std::getenv("NWIIU_SO_AUDIT_JOBS");
            if (v == nullptr || std::strchr(v, '-') == nullptr) return std::pair<uint64_t, uint64_t>{1, 0};
            return std::pair<uint64_t, uint64_t>{std::strtoull(v, nullptr, 10),
                                                 std::strtoull(std::strchr(v, '-') + 1, nullptr, 10)};
        }()};
    std::unique_ptr<Gx2StreamPool> stream_pool_{prep_gate("NWIIU_VTX_INTERN")
        ? std::make_unique<Gx2StreamPool>() : nullptr};
    uint64_t prep_seen_invalidates_{};
    uint32_t prep_inv_logged_{};
    uint64_t prep_unbounded_invalidates_{};
    bool prep_stats_on_{std::getenv("NWIIU_PREP_STATS") != nullptr};
    uint64_t prep_ns_shader_{}, prep_ns_streams_{};
    std::chrono::steady_clock::time_point prep_clock() const {
        return prep_stats_on_ ? std::chrono::steady_clock::now()
                              : std::chrono::steady_clock::time_point{};
    }
    uint64_t prep_since(std::chrono::steady_clock::time_point t0) const {
        return prep_stats_on_
                   ? static_cast<uint64_t>(
                         std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now() - t0)
                             .count())
                   : 0;
    }
    std::vector<uint32_t> prep_source_indices_;
    std::vector<uint32_t> prep_triangles_;
    uint64_t prep_stats_swap_{};
    uint64_t prep_verts_decoded_{}, prep_verts_legacy_{}, prep_draws_{},
        prep_fallback_draws_{};
    SharedTranslation uncached_shader_;
    // wwhd3 NWIIU_SHADER_ASYNC_DISK_HIT: in-line disk-hit loads per swap (0 = off).
    const uint32_t async_disk_hit_budget_{
        shader_async::disk_hit_budget(NWII_CACHED_GETENV("NWIIU_SHADER_ASYNC_DISK_HIT"))};
    shader_async::SwapBudget async_disk_hit_swap_;
    // nxshcache NWIIU_SHADER_DISK_MEMO (default on, =0 off): render-thread memo in front of the shader disk cache.
    const bool disk_memo_on_{diskmemo::enabled_from(NWII_CACHED_GETENV("NWIIU_SHADER_DISK_MEMO"))};
    diskmemo::Memo<LatteTranslation> disk_memo_;
    diskmemo::Census disk_census_;
    shcache::ThreadDiskReads disk_reads_base_{};
    diskmemo::Stats disk_memo_base_{};
    uint64_t disk_report_swap_{};
    std::unordered_map<uint64_t, SharedTranslation> shader_content_memo_;  // pmspike
    std::mutex ready_translations_mutex_;  // pmasync worker -> render thread
    // inltrans2 NWIIU_SHADER_ASYNC_DEDUPE: content -> (input, translation), own lock.
    transdedupe::Table<OwnedShaderInput, LatteTranslation> translate_dedupe_;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t, uint64_t>,
             LatteTranslation>
        ready_translations_;
    std::array<Target, 5> scan_targets_{};
    // pmload NWIIU_RES_SCALE: scene targets at N x guest size (res_scale.h).
    resscale::Config res_cfg_{resscale::config_from_env(
        [](const char* name) { return std::getenv(name); })};
    // NWIIU_RT_SCALE (rt_scale.h): per-target redefine rules (size + guest
    // format + usage); a hit wins over the NWIIU_RES_SCALE size allowlist.
    std::vector<rtscale::Rule> rt_rules_{[] {
        auto rules = rtscale::parse_rules(std::getenv("NWIIU_RT_SCALE"));
        rtscale::add_render_scale(rules, std::getenv("NWIIU_NX_RENDER_SCALE"));
        if (const auto w = dynres::parse(std::getenv("NWIIU_NX_RENDER_SCALE")); w.on)
            dynres::set_scene_rule(rules, dynres::Controller(w.min, w.max).scale());
        return rules;
    }()};
    // nxscalectl: NWIIU_NX_RENDER_SCALE=auto controller and NWIIU_NX_UI_NATIVE (dynres.h).
    dynres::Word dres_word_{dynres::parse(std::getenv("NWIIU_NX_RENDER_SCALE"))};
    dynres::Controller dres_{dres_word_.min, dres_word_.max};
    bool ui_native_on_{[on = dynres::parse(std::getenv("NWIIU_NX_RENDER_SCALE")).on] {
        const char* v = std::getenv("NWIIU_NX_UI_NATIVE");
        return v != nullptr ? v[0] == '1' : on;
    }()};
    dynres::UiNative ui_;
    bool dres_primed_{false};
    uint64_t dres_busy_ns_{0}, dres_main_ns_{0}, dres_wall_ns_{0}, dres_swaps_{0}, dres_retargets_{0};

    static bool scene_sized(uint32_t w, uint32_t h) { return w == 1280 && h == 720; }

    // Re-creates one colour target at factor k, keeping its picture (filtered stretch).
    void retarget_color(WiiUGpu::Texture& t, rtscale::Result k) {
        if (t.scale == k.up && t.down == k.down) return;
        auto next = gpu_->create_target(t.width, t.height, {}, t.format, k.up, k.down);
        gpu_->blit_stretch(t, next);
        ui_.rekey(t.handle, next.handle);
        gpu_->release(t);
        t = next;
        ++dres_retargets_;  // moves pkt_tex_epoch: cached Texture copies are dropped
    }

    // The notch moved: every scene-sized target follows. Only at a swap.
    void dynres_apply() {
        const auto t0 = std::chrono::steady_clock::now();
        dynres::set_scene_rule(rt_rules_, dres_.scale());
        gpu_->flush();
        for (auto& [key, t] : gpu_targets_) {
            if (!scene_sized(t.width, t.height) || ui_.is_native(t.handle)) continue;
            retarget_color(t, rts(t.width, t.height, std::get<3>(key), rtscale::Usage::color));
        }
        for (auto& [key, entry] : depth_targets_) {
            const uint32_t w = std::get<1>(key), h = std::get<2>(key);
            if (!scene_sized(w, h)) continue;
            const auto k = rts(w, h, std::get<3>(std::get<0>(key)), rtscale::Usage::depth);
            if (entry.texture.scale == k.up && entry.texture.down == k.down) continue;
            auto next = gpu_->create_depth_target(w, h, k.up, k.down);
            gpu_->release(entry.texture);  // depth is cleared by the next frame before use
            entry.texture = next;
            if (!entry.pending.pending()) entry.pending = fresh_depth_clear();
            ++entry.writes;
            ++dres_retargets_;
        }
        const auto drop = [&](auto& map, auto scene) {
            for (auto it = map.begin(); it != map.end();) {
                if (scene(*it)) {
                    gpu_->release(it->second);
                    it = map.erase(it);
                    ++dres_retargets_;
                } else {
                    ++it;
                }
            }
        };
        drop(gpu_sample_copies_, [](const auto& e) { return scene_sized(e.second.width, e.second.height); });
        drop(depth_snapshots_, [](const auto& e) { return scene_sized(e.second.width, e.second.height); });
        drop(mrt_placeholders_, [](const auto& e) { return scene_sized(std::get<0>(e.first), std::get<1>(e.first)); });
        drop(depth_only_placeholders_,
             [](const auto& e) { return scene_sized(std::get<0>(e.first), std::get<1>(e.first)); });
        for (auto it = layered_targets_.begin(); it != layered_targets_.end();) {
            if (scene_sized(it->second.texture.width, it->second.texture.height)) {
                gpu_->release(it->second.texture);
                it = layered_targets_.erase(it);
                ++dres_retargets_;
            } else {
                ++it;
            }
        }
        std::fprintf(stderr, "dynres: step swap=%llu scale=%.3f busy%%=%.1f main_ms=%.1f hitch_ms=%.1f\n",
                     static_cast<unsigned long long>(swap_count_), dres_.scale(), dres_.busy_pct(), dres_.main_ms(),
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }

    // One presented frame: feed the controller.
    void dynres_swap() {
        if (!dres_word_.on || !gpu_) return;
        const auto busy_fn = dynres::busy_source().load(std::memory_order_relaxed);
        const uint64_t busy = busy_fn != nullptr ? busy_fn() : 0;
        const uint64_t main = dynres::main_cpu_ns().load(std::memory_order_relaxed);
        const uint64_t wall = framecost::now_ns();
        if (dres_primed_) {
            dynres::Sample s;
            s.wall_ms = double(wall - dres_wall_ns_) / 1e6;
            s.gpu_ms = double(busy - dres_busy_ns_) / 1e6;
            s.main_ms = main >= dres_main_ns_ ? double(main - dres_main_ns_) / 1e6 : 0.0;
            const uint32_t iv = dynres::intervals().load(std::memory_order_relaxed);
            s.interval_now = iv & 0xFF;
            s.interval_base = (iv >> 8) & 0xFF;
            if (dres_.on_swap(s)) dynres_apply();
        }
        dres_primed_ = true;
        dres_busy_ns_ = busy;
        dres_main_ns_ = main;
        dres_wall_ns_ = wall;
        if (++dres_swaps_ % 300 == 0) {
            std::fprintf(stderr, "dynres: swap=%llu scale=%.3f busy%%=%.1f main_ms=%.1f steps=%llu retargets=%llu\n",
                         static_cast<unsigned long long>(swap_count_), dres_.scale(), dres_.busy_pct(),
                         dres_.main_ms(), static_cast<unsigned long long>(dres_.steps()),
                         static_cast<unsigned long long>(dres_retargets_));
        }
    }

    // UI at native: at each TV scan copy of a GPU target.
    void ui_native_scan(const TargetKey& key, WiiUGpu::Texture& t) {
        if (!scene_sized(t.width, t.height)) return;
        const auto change = ui_.on_scan(t.handle);
        if (change == dynres::UiNative::Change::none) return;
        const bool native = change == dynres::UiNative::Change::native;
        gpu_->flush();
        retarget_color(t, native ? rtscale::Result{1, 1}
                                 : rts(t.width, t.height, std::get<3>(key), rtscale::Usage::color));
        std::fprintf(stderr, "dynres-ui: scan buffer %08X %ux%u -> %s\n", std::get<0>(key), t.width, t.height,
                     native ? "native (no scaled depth, no size-bound copy)" : "scaled (scene depth or copy)");
    }
    rtscale::Result rts(uint32_t w, uint32_t h, int64_t fmt, rtscale::Usage usage) const {
        if (!rt_rules_.empty()) {
            const auto r = rtscale::match(rt_rules_, w, h, fmt, usage);
            if (r.changed()) {
                static std::set<std::tuple<uint32_t, uint32_t, int64_t, int>> seen;
                if (seen.insert({w, h, fmt, static_cast<int>(usage)}).second) {
                    std::fprintf(stderr, "RT-SCALE target %ux%u fmt %lld %s -> up %u down %u\n",
                                 w, h, static_cast<long long>(fmt),
                                 usage == rtscale::Usage::depth ? "depth" : "color",
                                 r.up, r.down);
                }
                return r;
            }
        }
        return {rs(w, h), 1};
    }
    uint32_t rs(uint32_t w, uint32_t h) const {
        const uint32_t k = resscale::scale_for(res_cfg_, w, h);
        if (res_cfg_.on()) {
            static std::set<std::pair<uint32_t, uint32_t>> seen;
            if (seen.insert({w, h}).second) {
                std::fprintf(stderr, "RES-SCALE target %ux%u -> x%u\n", w, h, k);
            }
        }
        return k;
    }
    // pmload NWIIU_UPSCALE=metalfx: spatial upscale of the presented TV frame.
    bool mfx_on_{metalfx::parse_enabled(std::getenv("NWIIU_UPSCALE")) &&
                 resscale::parse_scale(std::getenv("NWIIU_RES_SCALE")) == 1};
    uint32_t mfx_scale_{metalfx::parse_scale(std::getenv("NWIIU_UPSCALE_SCALE"))};
    // pm-mfx: sharpness switches (metalfx_upscale.h).
    float mfx_lod_bias_{mfx_on_ ? metalfx::parse_lod_bias(
                                      std::getenv("NWIIU_UPSCALE_LOD_BIAS"), mfx_scale_)
                                : 0.0f};
    metalfx::Options mfx_options_{
        metalfx::parse_color_mode(std::getenv("NWIIU_UPSCALE_COLOR")),
        metalfx::parse_sharpen(std::getenv("NWIIU_UPSCALE_SHARPEN")),
        metalfx::parse_zerocopy(std::getenv("NWIIU_UPSCALE_ZEROCOPY")),
        metalfx::parse_defer(std::getenv("NWIIU_UPSCALE_DEFER"))};
    bool mfx_stats_{std::getenv("NWIIU_UPSCALE_STATS") != nullptr &&
                    std::getenv("NWIIU_UPSCALE_STATS")[0] == '1'};
    metalfx::Timing mfx_sum_{};
    uint32_t mfx_frames_{};
    std::array<SDL_Texture*, metalfx::kSurfaceRing> mfx_ring_tex_{};
    int mfx_zc_slot_{-1};
    bool mfx_zc_on_{};
    // pm-mfx step 3 NWIIU_UPSCALE_GPU_INPUT=1
    bool mfx_gpu_in_gate_{std::getenv("NWIIU_UPSCALE_GPU_INPUT") != nullptr &&
                          std::string_view(std::getenv("NWIIU_UPSCALE_GPU_INPUT")) == "1"};
    bool mfx_gpu_in_tried_{};
    uint32_t mfx_gpu_in_fail_{};
    metalfx::Spatial mfx_;
    uint32_t mfx_in_w_{}, mfx_in_h_{};
    bool mfx_failed_{};
    MacMenuControls menu_controls_;
    std::optional<GamePadLayout> requested_layout_;
    std::optional<uint32_t> requested_upscale_;
    GamePadLayout shown_layout_{GamePadLayout::hidden};
    uint32_t shown_upscale_{};

    static void request_input_control(void* context, InputControlAction action, int index,
                                      const char* value, InputControlsView& view) {
        static_cast<WiiURenderer*>(context)->input_controls_.configure(action, index, value, view);
    }

    static void request_menu_control(void* context, MenuControl control, int value) {
        auto& renderer = *static_cast<WiiURenderer*>(context);
        switch (control) {
            case MenuControl::gamepad:
                renderer.requested_layout_ = static_cast<GamePadLayout>(value);
                break;
            case MenuControl::upscale:
                renderer.requested_upscale_ = static_cast<uint32_t>(value);
                break;
            case MenuControl::toggle_mute:
                if (!renderer.toggle_audio_mute()) {
                    std::fprintf(stderr, "SDL audio mute: %s\n", SDL_GetError());
                }
                break;
        }
    }

    uint32_t active_upscale() const { return mfx_on_ && !mfx_failed_ ? mfx_scale_ : 1u; }

    void apply_menu_controls() {
        if (requested_layout_) {
            gamepad_display_.select_layout(*requested_layout_);
            requested_layout_.reset();
        }
        if (requested_upscale_) {
            const uint32_t scale = *requested_upscale_;
            requested_upscale_.reset();
            if (!res_cfg_.on() && scale != active_upscale()) {
                scan_async_drain();
                SDL_FlushRenderer(renderer_);
                mfx_.reset();
                release_mfx_ring();
                mfx_zc_on_ = false;
                mfx_gpu_in_tried_ = false;
                mfx_gpu_in_fail_ = 0;
                mfx_failed_ = false;
                mfx_on_ = scale > 1;
                mfx_scale_ = scale;
                mfx_lod_bias_ = metalfx::parse_lod_bias(
                    NWII_CACHED_GETENV("NWIIU_UPSCALE_LOD_BIAS"), scale);
            }
        }
        const auto layout = gamepad_display_.layout();
        const auto scale = active_upscale();
        if (layout != shown_layout_ || scale != shown_upscale_) {
            menu_controls_.update(static_cast<int>(layout), scale);
            shown_layout_ = layout;
            shown_upscale_ = scale;
        }
    }

    // Extra present factor for the TV scan frame of an unscaled (1x) target.
    uint32_t present_up(uint32_t scan_target, uint32_t target_scale) const {
        return scan_target == 1 && target_scale == 1 && mfx_on_ && !mfx_failed_
                   ? mfx_scale_
                   : 1u;
    }
    void release_mfx_ring() {
        for (auto*& t : mfx_ring_tex_) {
            SDL_DestroyTexture(t);
            t = nullptr;
        }
        mfx_zc_slot_ = -1;
        for (auto& scan : scan_targets_) {
            scan.present = nullptr;
        }
    }
    // pm-mfx zero-copy: one SDL Metal renderer texture per IOSurface ring slot.
    bool build_mfx_ring(uint32_t w, uint32_t h) {
        release_mfx_ring();
        const char* name = SDL_GetRendererName(renderer_);
        if (!mfx_.surface_mode() || name == nullptr || std::string_view(name) != "metal") {
            return false;
        }
        for (uint32_t i = 0; i < metalfx::kSurfaceRing; ++i) {
            const SDL_PropertiesID props = SDL_CreateProperties();
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,
                                  SDL_PIXELFORMAT_ARGB8888);  // BGRA bytes
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER,
                                  SDL_TEXTUREACCESS_STATIC);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, w);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, h);
            SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_METAL_PIXELBUFFER_POINTER,
                                   mfx_.surface(i));
            mfx_ring_tex_[i] = SDL_CreateTextureWithProperties(renderer_, props);
            SDL_DestroyProperties(props);
            if (mfx_ring_tex_[i] == nullptr ||
                !SDL_SetTextureScaleMode(mfx_ring_tex_[i], SDL_SCALEMODE_LINEAR) ||
                !SDL_SetTextureBlendMode(mfx_ring_tex_[i], SDL_BLENDMODE_NONE)) {
                std::fprintf(stderr, "METALFX zero-copy SDL texture failed: %s\n",
                             SDL_GetError());
                release_mfx_ring();
                return false;
            }
        }
        return true;
    }
    // pixels (in_w x in_h RGBA8) -> up x larger; falls back to nearest when
    // MetalFX is unavailable so the texture size always matches. Zero-copy:
    // returns the ring texture to present (pixels keep the 1x frame);
    // otherwise nullptr and pixels hold the up x frame.
    SDL_Texture* present_upscale(uint32_t in_w, uint32_t in_h, uint32_t up,
                                 std::vector<uint8_t>& pixels) {
        if (up <= 1) {
            return nullptr;
        }
        ensure_mfx(in_w, in_h, up);
        return upscale_cpu_input(in_w, in_h, up, pixels);
    }
    // (Re)configures the scaler for in_w x in_h -> up x (once per size).
    void ensure_mfx(uint32_t in_w, uint32_t in_h, uint32_t up) {
        if (!mfx_failed_ && !mfx_gpu_in_tried_) {
            mfx_gpu_in_tried_ = true;
            // pm-mfx step 3: borrow the SDL_GPU Metal device before the first configure
            if (mfx_gpu_in_gate_ && mfx_options_.surface_out) {
                const bool ok = mfx_.use_device(gpu_->metal_device(), gpu_->metal_queue());
                std::fprintf(stderr, "METALFX gpu-input %s defer=%d\n",
                             ok ? "on (shared SDL_GPU MTLDevice, no 1x readback)"
                                : "unavailable (stock SDL / not Metal): readback path",
                             mfx_options_.defer ? 1 : 0);
            }
        }
        if (!mfx_failed_ &&
            (!mfx_.ready() || mfx_in_w_ != in_w || mfx_in_h_ != in_h)) {
            bool ok = mfx_.configure(in_w, in_h, in_w * up, in_h * up, mfx_options_);
            mfx_zc_on_ = false;
            if (ok && mfx_options_.surface_out) {
                mfx_zc_on_ = build_mfx_ring(in_w * up, in_h * up);
                if (!mfx_zc_on_) {  // gated fallback: today's copy path
                    auto copy = mfx_options_;
                    copy.surface_out = false;
                    ok = mfx_.configure(in_w, in_h, in_w * up, in_h * up, copy);
                }
                std::fprintf(stderr, "METALFX zero-copy %s\n",
                             mfx_zc_on_ ? "on (IOSurface ring, no readback/upload)"
                                        : "unavailable: copy path");
            }
            if (ok) {
                mfx_in_w_ = in_w;
                mfx_in_h_ = in_h;
                std::fprintf(stderr,
                             "METALFX spatial scaler %ux%u -> %ux%u color=%s sharpen=%.2f "
                             "lod_bias=%.2f\n",
                             in_w, in_h, in_w * up, in_h * up,
                             mfx_options_.color == metalfx::ColorMode::srgb ? "srgb"
                                                                            : "perceptual",
                             mfx_options_.sharpen, mfx_lod_bias_);
            } else {
                mfx_failed_ = true;
                std::fprintf(stderr, "METALFX unavailable: nearest upscale\n");
            }
        }
    }
    void add_mfx_stats() {
        if (!mfx_stats_) {
            return;
        }
        const auto& t = mfx_.last_timing();
        mfx_sum_.upload_ms += t.upload_ms;
        mfx_sum_.gpu_ms += t.gpu_ms;
        mfx_sum_.readback_ms += t.readback_ms;
        if (++mfx_frames_ == 300) {
            std::fprintf(stderr,
                         "METALFX-STATS frames=300 upload_ms=%.3f gpu_ms=%.3f "
                         "readback_ms=%.3f total_ms=%.3f input=%s\n",
                         mfx_sum_.upload_ms / 300, mfx_sum_.gpu_ms / 300,
                         mfx_sum_.readback_ms / 300,
                         (mfx_sum_.upload_ms + mfx_sum_.gpu_ms + mfx_sum_.readback_ms) / 300,
                         mfx_.shared_device() ? "gpu" : "cpu");
            mfx_sum_ = {};
            mfx_frames_ = 0;
        }
    }
    // pm-mfx step 3: the scaler reads the SDL_GPU target directly (see
    // metalfx::gpu_input_eligible). nullptr = not taken (caller reads back).
    SDL_Texture* present_upscale_gpu(const WiiUGpu::Texture& source, uint32_t in_w,
                                     uint32_t in_h, uint32_t up, ScanTransfer xfer) {
        if (!mfx_gpu_in_gate_ || up <= 1 || mfx_failed_ || source.down > 1 ||
            (xfer != ScanTransfer::none && xfer != ScanTransfer::encode)) {
            return nullptr;
        }
        ensure_mfx(in_w, in_h, up);
        if (!metalfx::gpu_input_eligible(mfx_gpu_in_gate_, mfx_zc_on_, mfx_.shared_device(), up,
                                         true) ||
            mfx_failed_) {
            return nullptr;
        }
        scan_async_drain();  // older async frames must not land after this one
        gpu_->flush();       // the frame's draws are on the shared queue before ours
        mfx_zc_slot_ = mfx_.upscale_texture_to_surface(gpu_->metal_texture(source),
                                                       xfer == ScanTransfer::encode);
        if (mfx_zc_slot_ < 0) {
            if (mfx_gpu_in_fail_++ < 4) {
                std::fprintf(stderr, "METALFX gpu-input frame failed: readback path\n");
            }
            return nullptr;
        }
        add_mfx_stats();
        return mfx_ring_tex_[static_cast<uint32_t>(mfx_zc_slot_)];
    }
    SDL_Texture* upscale_cpu_input(uint32_t in_w, uint32_t in_h, uint32_t up,
                                   std::vector<uint8_t>& pixels) {
        std::vector<uint8_t> out;
        SDL_Texture* zc = nullptr;
        if (!mfx_failed_ && mfx_zc_on_) {
            mfx_zc_slot_ = mfx_.upscale_to_surface(pixels.data());
            zc = mfx_zc_slot_ >= 0 ? mfx_ring_tex_[static_cast<uint32_t>(mfx_zc_slot_)]
                                   : nullptr;
        }
        if (!mfx_failed_ && (zc != nullptr || (!mfx_zc_on_ && mfx_.upscale(pixels.data(), out)))) {
            if (zc == nullptr) {
                pixels = std::move(out);
            }
            add_mfx_stats();
            return zc;
        }
        mfx_failed_ = true;
        if (mfx_zc_on_) {
            release_mfx_ring();
            mfx_zc_on_ = false;
        }
        pixels = resscale::upsample_nearest(pixels.data(), in_w, in_h, 4, up);
        return nullptr;
    }
    // yoshiseam NWIIU_PRESENT_HOLD
    presenthold::Gate hold_gate_{presenthold::config_from_env(
        [](const char* name) { return std::getenv(name); })};
    uint64_t hold_skipped_base_{};
    bool present_hold_shown_{};
    framespike::Log spike_log_;
    std::chrono::steady_clock::time_point spike_last_{};
    uint64_t spike_holds_{};
    // yoshitrans NWIIU_LOAD_BLOCK
    loadblock::Window load_block_{loadblock::config_from_env(
        [](const char* k) { return std::getenv(k); })};
    uint64_t load_block_inline_{};
    uint64_t load_block_async_{};      // inltrans: window misses sent to the pool
    inlinewhy::Counts inline_why_;     // inltrans NWIIU_SHADER_INLINE_WHY
    uint64_t load_block_opens_base_{};
    bool load_block_logged_active_{};
    uint64_t hold_on_swap_{}, hold_on_ms_{}, hold_built_base_{}, hold_leaked_{};
    // pmload NWIIU_LOAD_OVERLAY
    loadscreen::Detector load_det_{loadscreen::config_from_env(
        [](const char* name) { return std::getenv(name); })};
    uint32_t load_fallback_draws_{};
    uint32_t load_draws_{};               // nxslow boot gate
    uint64_t load_last_present_ms_{};     // last swap/card present (boot idle redraw)
    uint64_t load_boot_since_ms_{};
    uint64_t load_boot_idle_frames_{};
    bool load_tv_copied_{};
    bool load_was_shown_{};
    uint64_t load_async_skipped_base_{};
    uint64_t load_unpatched_base_{};
    // pmspeed2 NWIIU_SCAN_ASYNC: fenced scan readbacks in flight.
    struct ScanAsyncSlot {
        WiiUGpu::AsyncRead read;
        uint64_t source_swap{};
        HostFormat format{};
        uint32_t bytes_per_texel{};
        uint32_t up{1};  // pmload: present upscale factor
        uint32_t scan_target{};
        uint32_t width{};
        uint32_t height{};
        bool plain{};  // tphd-perf NWIIU_SCAN_ASYNC=2: RGBA8 bytes, no encode
    };
    bool shared_renderer_{};
    present_geometry::GpuWindowSize gpu_window_size_{};

    bool begin_window_frame(int width, int height) {
        return SDL_SetRenderTarget(renderer_, nullptr) &&
               (!shared_renderer_ || gpu_window_size_.synchronize(renderer_, width, height));
    }

    void begin_progress_frame() {
        loadblock::card_in_frame_flag().store(true, std::memory_order_relaxed);  // prewarm / boot card frame
        int w = 0, h = 0;
        if ((shared_renderer_ && !SDL_GetRenderOutputSize(renderer_, &w, &h)) ||
            !begin_window_frame(w, h)) {
            fail("SDL progress frame");
        }
    }
    bool scan_direct_{};
    // pmbest7: GPU sRGB encode words for the direct scan copy (scan_async.h scan_gpu_encode_allowed)
    bool scan_direct_rgb10_on_{prep_gate("NWIIU_SCAN_DIRECT_RGB10")};
    bool scan_direct_float_on_{prep_gate("NWIIU_SCAN_DIRECT_FLOAT") || prep_gate("NWIIU_SCAN_DIRECT_R11")};
    uint32_t scan_direct_declines_logged_{};
    uint32_t scan_direct_declined_mask_{};
    bool scan_timing_{scan_async_enabled(NWII_CACHED_GETENV("NWIIU_SCAN_TIMING"))};
    struct ScanCost {
        uint64_t copy_ns{}, acquire_ns{}, submit_ns{}, fence_ns{}, present_ns{};
    } scan_cost_;
    uint64_t scan_reported_blocks_{};

    void report_scan_cost() {
        // Timers overlap. Acquisition includes slot retirements, which
        // include fence waits. Fence waits can also occur at swap or drain.
        const auto& tv = scan_targets_[1];
        const auto& pad = scan_targets_[4];
        framelog::print("PAIR %llu %llu %llu %d %zu\n",
                     static_cast<unsigned long long>(swap_count_),
                     static_cast<unsigned long long>(tv.source_swap),
                     static_cast<unsigned long long>(pad.source_swap),
                     static_cast<int>(present_geometry::window_presentable(SDL_GetWindowFlags(window_))),
                     scan_ring_.in_flight());
        framelog::print("SCAN-TIME swap=%llu direct_tv=%d direct_pad=%d blocked=%llu "
                     "copy_ms=%.4f acquire_ms=%.4f submit_ms=%.4f fence_ms=%.4f "
                     "swap_ms=%.4f present_ms=%.4f\n",
                     static_cast<unsigned long long>(swap_count_),
                     tv.direct != nullptr, pad.direct != nullptr,
                     static_cast<unsigned long long>(scan_async_blocked_ - scan_reported_blocks_),
                     scan_cost_.copy_ns / 1e6, scan_cost_.acquire_ns / 1e6,
                     scan_cost_.submit_ns / 1e6, scan_cost_.fence_ns / 1e6,
                     last_swap_ns_ / 1e6, scan_cost_.present_ns / 1e6);
        scan_cost_ = {};
        scan_reported_blocks_ = scan_async_blocked_;
    }

    ScanAsyncRing<3> scan_ring_;
    ScanPair scan_pair_;
    std::array<ScanAsyncSlot, 3> scan_slots_{};
    uint64_t scan_async_blocked_{};
    Target feedback_target_;
    std::set<std::string> dumped_;
    SdlEventPump event_pump_;
    uint64_t swap_count_{};
    std::atomic<uint64_t> guest_swaps_pub_{0};  // best5: = swap_count_, for other threads (Switch splash)
    native_movie::FrameClassifier movie_cls_;
    std::vector<uint32_t> movie_sampled_;
    std::optional<uint32_t> movie_present_;
    std::shared_ptr<const native_movie::Frame> movie_last_;
    SDL_Texture* movie_texture_{};
    uint32_t movie_width_{};
    uint32_t movie_height_{};
    uint32_t movie_nv12_serial_{};
    std::vector<uint8_t> movie_rgba_;
    uint64_t movie_presents_{};
    uint64_t movie_skipped_{};
    uint64_t movie_trace_logs_{};
    uint32_t movie_idle_swaps_{};
    bool movie_tag_seen_{};
    uint32_t dbg_ub_addr_{};  // debug
    uint64_t scan_copies_{};
    uint64_t composite_logs_{};
    uint64_t probe_logs_{};
    uint64_t scan_probe_logs_{};
    uint64_t clear_logs_{};
    uint64_t quad_logs_{};
    uint64_t overlay_logs_{};
    std::map<SDL_Texture*, std::array<float, 4>> pending_clears_;
    // pmrender: NWIIU_RASTER_STATE=1 (default off) - depth + raster state.
    bool raster_on_{raster_state_enabled(NWII_CACHED_GETENV("NWIIU_RASTER_STATE"))};
    // yoshicolour NWIIU_SPECIAL_STATE=1 (runtime/special_state.h); off = legacy.
    bool special_state_on_{envparse::flag(NWII_CACHED_GETENV("NWIIU_SPECIAL_STATE"))};
    specialstate::Census special_census_;
    // seamfable NWIIU_SPECIAL_WINDOW=1: state-0 window-space rects (needs NWIIU_SPECIAL_STATE).
    bool special_window_on_{special_state_on_ && envparse::flag(NWII_CACHED_GETENV("NWIIU_SPECIAL_WINDOW"))};
    uint64_t special_window_done_{}, special_window_refused_{};
    unsigned special_window_logged_[2]{};
    uint64_t special_clears_{}, special_unaliased_{}, special_targets_cleared_{}, special_created_{};
    unsigned special_logged_{}, special_noop_logged_{};
    std::unique_ptr<Gx2State> special_unalias_;
    HintedMap<drawpkt::CountedMap<std::map<DepthMapKey, DepthEntry, KeyLess>>> depth_targets_;  // nxdrawpkt: counts inserts
    std::map<TargetKey, DepthClear, KeyLess> pending_depth_clears_;
    struct RasterTrace {
        uint64_t draws{}, depth{}, test{}, write{}, stencil{}, cull{},
            mask_partial{}, half_z{}, viewport{}, scissor{}, clears{};
    } rt_;
    SDL_GPUTexture* bound_depth_{};
    // pmfix: F1 NWIIU_MRT_ACTIVE (active colour set), F2 NWIIU_DEPTH_SAMPLE_FIX
    // (depth-as-texture from the current draw's attachment). Both default off.
    bool mrt_active_on_{use_active_mrt(NWII_CACHED_GETENV("NWIIU_MRT_ACTIVE"),
                                       rt_formats_on_, raster_on_)};
    TargetKey cur_depth_key_{};
    bool depth_feedback_on_{rt_direct_sample_enabled(
        NWII_CACHED_GETENV("NWIIU_DEPTH_FEEDBACK"))};
    bool depth_fix_on_{rt_direct_sample_enabled(
        NWII_CACHED_GETENV("NWIIU_DEPTH_SAMPLE_FIX"))};
    bool color_array_on_{latte_tex_array_enabled() &&
                         mrt_active_enabled(NWII_CACHED_GETENV("NWIIU_RT_COLOR_ARRAY"))};
    bool rt_mip_on_{rt_mip_enabled(NWII_CACHED_GETENV("NWIIU_RT_MIP"))};
    bool tex_r16_on_{tex_r16_enabled(NWII_CACHED_GETENV("NWIIU_TEX_R16"))};
    // zgfx2: R4_G4 in the sampled (red = low nibble) order, gx2_format.h;
    // default on, NWIIU_TEX_R4G4_SWAP=0 restores the upload order.
    bool tex_r4g4_swap_{tex_r4g4_swap_enabled(NWII_CACHED_GETENV("NWIIU_TEX_R4G4_SWAP"))};
    bool vtx_int_on_{vtx_int_enabled(NWII_CACHED_GETENV("NWIIU_VTX_INT"))};
    // pm-prepdraw: NWIIU_PREP_DRAW (stage 0 implements only =profile; =1 and
    // =verify are not implemented yet and behave as off).
    prepdraw::Mode prep_draw_mode_{prepdraw::parse_mode(NWII_CACHED_GETENV("NWIIU_PREP_DRAW"))};
    prepdraw::Table<PrepRecord> prep_draw_;
    std::vector<drawprep::StreamKey> prep_keys_;
    std::unordered_map<uint64_t, uint8_t> prep_stale_counts_;
    uint64_t rbound_stale_resets_{};  // nxrendergrow (verify: would-be resets)
    std::unordered_set<uint64_t> prep_blacklist_;
    uint64_t prep_blacklist_epoch_{};  // nxdrawpkt slot 3: moves on every blacklist insert / clear
    uint64_t prep_serial_{};           // nxdrawpkt slot 3: PrepRecord::serial source
    size_t prep_draw_bytes_{};
    size_t prep_draw_budget_{[] {
        const char* v = NWII_CACHED_GETENV("NWIIU_PREP_DRAW_MB");
        const unsigned long long mb = v != nullptr ? std::strtoull(v, nullptr, 10) : 64;
        return static_cast<size_t>(mb == 0 ? 64 : mb) << 20;
    }()};
    std::vector<uint8_t> prep_draw_index_copy_;
    // nucp S1 NWIIU_PREP_INDEX_MEMO=1|verify: index digest once per swap.
    prepdraw::MemoMode index_memo_mode_{
        prepdraw::parse_memo_mode(NWII_CACHED_GETENV("NWIIU_PREP_INDEX_MEMO"))};
    prepdraw::IndexMemo index_memo_;
    // nucp S1 NWIIU_UNIFORM_DIRECT=1|verify: reused per-stage uniform images.
    unidirect::Mode uniform_direct_mode_{
        unidirect::parse_mode(NWII_CACHED_GETENV("NWIIU_UNIFORM_DIRECT"))};
    std::vector<uint32_t> uni_scratch_vs_, uni_scratch_ps_;
    // nxublock NWIIU_NX_UBLOCK_BIND=profile|verify (ublock_bind.h): step-0 counters + CPU slot model; null = off.
    struct UblockState {
        ublock::Mode mode{};
        ublock::Census census;
        std::unique_ptr<ublock::Mirror> mirror;  // verify only (CPU model)
        std::vector<ublock::Use> uses;
        std::vector<uint8_t> raw;
        bool test_stale{};  // negative control: the mirror never sees a key change
        // step 1 (=1): GPU-backed slots, bound by the stream path (WiiUGpu::set_ublock_binds)
        bool bind_verify{};   // NWIIU_NX_UBLOCK_VERIFY=1: compare every referenced vector with the bound GPU copy
        bool test_nozero{};   // negative control: slot tails past the block are not zero
        uint64_t retire_swaps{4};
        std::unique_ptr<ublock::ChunkBacking> backing;
        std::unique_ptr<ublock::Mirror> bind_mirror;
        uint64_t zero_gpu{};
        uint8_t* zero_cpu{};
        bool bind_broken{};  // no GPU memory at all: every block binds the zero slot (counted as fail)
        std::array<std::vector<ublock::UBind>, 2> binds;
        std::vector<uint32_t> packed;  // verify: the packed image of a bound stage
    };
    std::unique_ptr<UblockState> ublock_{[]() -> std::unique_ptr<UblockState> {
        const ublock::Mode word = ublock::parse_mode(std::getenv("NWIIU_NX_UBLOCK_BIND"));
        // step 1: "1" runs the bind path when the backend, the stream path and the read rules allow it (the
        // translator asks the same question: ublock_glsl.h bind_requested); otherwise it runs as profile
        const char* refusal = word != ublock::Mode::On ? nullptr
                              : !WiiUGpu::ublock_range_api() ? "no range-binding backend in this build"
                                                             : ublock::bind_refusal();
        const ublock::Mode mode = word == ublock::Mode::On && refusal != nullptr ? ublock::Mode::Profile : word;
        if (mode == ublock::Mode::Off) return nullptr;
        auto u = std::make_unique<UblockState>();
        u->mode = mode;
        if (mode == ublock::Mode::Verify) u->mirror = std::make_unique<ublock::Mirror>();
        const auto flag = [](const char* name) {
            const char* v = std::getenv(name);
            return v != nullptr && v[0] == '1';
        };
        u->test_stale = flag("NWIIU_NX_UBLOCK_TEST_STALE");
        u->bind_verify = mode == ublock::Mode::On && flag("NWIIU_NX_UBLOCK_VERIFY");
        u->test_nozero = flag("NWIIU_NX_UBLOCK_TEST_NOZERO");
        if (const char* r = std::getenv("NWIIU_NX_UBLOCK_RETIRE"); r != nullptr && r[0] >= '2' && r[0] <= '9')
            u->retire_swaps = static_cast<uint64_t>(r[0] - '0');
        ublock::push_counters().on.store(true, std::memory_order_relaxed);
        if (mode == ublock::Mode::On)
            std::fprintf(stderr, "nxublock: mode=1 bind path (blocks at bindings 1..%u, slots retire after %llu swaps%s)\n",
                         ublock::kMaxBlocksPerStage, static_cast<unsigned long long>(u->retire_swaps),
                         u->bind_verify ? ", verify every referenced vector" : "");
        else
            std::fprintf(stderr, "nxublock: mode=%s%s%s%s bindings/stage=%u max_blocks=%u (counters%s, no behaviour change)\n",
                         ublock::mode_name(mode), refusal ? " (word 1 refused: " : "", refusal ? refusal : "",
                         refusal ? ")" : "", ublock::kDkUniformBindings, ublock::kMaxBlocksPerStage,
                         mode == ublock::Mode::Verify ? " + slot model compare" : "");
        return u;
    }()};
    // nxzfill NWIIU_NX_ZFILL_SKIP=1: what of each scratch image is already zero.
    unidirect::ZeroTails uni_zero_vs_, uni_zero_ps_;
    unidirect::ZeroTails* uni_zero_cur_vs_ = &uni_zero_vs_;  // nxL1A: this draw's vertex ZeroTails
    const bool zfill_skip_{[] {
        const char* v = NWII_CACHED_GETENV("NWIIU_NX_ZFILL_SKIP");
        return v != nullptr && v[0] == '1';
    }()};
    uint64_t uni_verify_draws_{}, uni_verify_bad_{};
    // nxregspan NWIIU_NX_UNIFORM_REGSPAN=profile|verify|1 (uniform_regspan.h). verify / 1 need the direct images,
    // the stream batch path and the zero ring; otherwise the word is refused (boot line) and runs as profile.
    const regspan::Mode regspan_mode_{[] {
        const regspan::Mode word = regspan::parse_mode(std::getenv("NWIIU_NX_UNIFORM_REGSPAN"));
        if (word == regspan::Mode::Off) return word;
        const char* refused = word == regspan::Mode::Profile
                                  ? nullptr
                                  : regspan::refusal(unidirect::parse_mode(std::getenv("NWIIU_UNIFORM_DIRECT")) ==
                                                         unidirect::Mode::On,
                                                     gpu_batch_mode());
        std::fprintf(stderr, "nxregspan: mode=%s%s%s%s\n", regspan::mode_name(refused ? regspan::Mode::Profile : word),
                     refused ? " (word refused: " : "", refused ? refused : "", refused ? ")" : "");
        return refused ? regspan::Mode::Profile : word;
    }()};
    const bool regspan_fault_{regspan::env_is("NWIIU_NX_UNIFORM_REGSPAN_FAULT", "short")};
    // nxdrawdirect NWIIU_NX_DD_USED (draw_direct.h; Switch only, off elsewhere)
    bool dx_used_on_{[] {
        const auto& w = drawdirect::words();
        if (w.any() || w.umbrella) std::fprintf(stderr, "%s\n", drawdirect::boot_line(w).c_str());
        return w.used;
    }()};
    drawdirect::Memo dx_memo_;
    // nxlive49 (runtime/live_words.h): render-domain live words, re-read at a swap after a SET (render thread).
    livew::Watch live_watch_;
    void live_apply() {
        const livew::Registry& r = livew::registry();
        const auto cm = drawcull::parse_mode(r.value("NWIIU_NX_DRAW_CULL").c_str());
        if (cm != cull_mode_) {  // memo / last-slice pointers may be stale from before: start over
            cull_keymemo_.clear();
            cull_last_t_ = nullptr;
            cull_last_ = nullptr;
            cull_mode_ = cm;
        }
        const auto tm = drawdeltatex::parse(r.value("NWIIU_NX_DRAW_DELTA_TEX").c_str());
        if (tm != dtex_mode_) {
            dtex_mode_ = tm;
            if (tm == drawdeltatex::Mode::off) dtex_.reset();
            else if (!dtex_) dtex_ = std::make_unique<drawdeltatex::State<PktTex>>(0u);
            else dtex_->reset();
        }
        bool used = false;
#if defined(__SWITCH__)
        const std::string u = r.value("NWIIU_NX_DD_USED");
        used = drawdirect::parse(std::getenv("NWIIU_NX_DRAW_DIRECT"), u.empty() ? nullptr : u.c_str(), nullptr, nullptr).used;
#endif
        if (used != dx_used_on_) {
            dx_used_on_ = used;
            uni_zero_vs_.reset();  // what is known zero in the scratch images: forget, the next assembly rewrites
            uni_zero_ps_.reset();
        }
        std::fprintf(stderr, "nxlive: render words swap=%llu draw_cull=%s draw_delta_tex=%d dd_used=%d\n",
                     static_cast<unsigned long long>(swap_count_), drawcull::mode_name(cull_mode_), int(dtex_mode_),
                     dx_used_on_ ? 1 : 0);
    }
    drawdirect::Stats dx_stats_;
    regspan::Census regspan_census_;
    std::vector<uint32_t> regspan_ref_;
    // nucp S1 NWIIU_DRAW_SCRATCH=1: gpu_draw's per-draw vectors reused.
    bool draw_scratch_on_{[] {
        const char* v = NWII_CACHED_GETENV("NWIIU_DRAW_SCRATCH");
        return (v != nullptr && v[0] == '1') || nxmalloc::on();  // nxmalloc NWIIU_NX_MALLOC=1 implies it
    }()};
    struct DrawScratch {
        std::vector<WiiUGpu::VertexStream> streams;
        std::vector<uint32_t> indices;
        std::vector<SampleTag> sample_tags;
        std::vector<WiiUGpu::Texture> vertex_sampled, sampled, mrt_targets;
        std::vector<SDL_GPUSampler*> ps_samplers;
    } draw_scratch_;
    std::vector<uint8_t> live_use_instance_;  // nxmalloc NWIIU_NX_MALLOC=1: live_use_publish's instance flags
    bool depth_copy_on_{rt_direct_sample_enabled(
        NWII_CACHED_GETENV("NWIIU_DEPTH_COPY"))};
    bool visual_trace_on_{NWII_CACHED_GETENV("NWIIU_VISUAL_TRACE") != nullptr ||
                          NWII_CACHED_GETENV("NWIIU_TARGET_DUMP") != nullptr ||
                          NWII_CACHED_GETENV("NWIIU_TARGET_PROBE") != nullptr};
    uint32_t cur_depth_image_{};
    TargetDumpGroup dump_pending_;
    uint64_t swap_base_draw_{};  // state.draw_count at the last swap (pmfix3)
    TexSource last_sample_src_{TexSource::static_upload};
    std::vector<Gx2RtKey> sample_outputs_;
    std::map<uint64_t, uint32_t> ps_export_masks_;
    std::map<uint32_t, std::pair<uint64_t, uint64_t>> gpu_write_stamps_;
    std::map<std::tuple<uint32_t, uint32_t, unsigned>, WiiUGpu::Texture> mrt_placeholders_;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, WiiUGpu::Texture>
        depth_only_placeholders_;  // wwhd4 NWIIU_DEPTH_ONLY_PASS
    uint64_t depth_only_passes_{};
    std::map<DepthMapKey, WiiUGpu::Texture, KeyLess> depth_snapshots_;
    std::map<TargetKey, DepthArrayEntry, KeyLess> depth_arrays_;  // wwhd4 NWIIU_DEPTH_ARRAY
    uint64_t depth_array_copies_{};
    uint32_t depth_array_logs_{};
    std::set<std::tuple<uint32_t, uint32_t, uint32_t>> shader_traces_;
    // csplazapre: last member, so its workers are joined before anything a
    // decode job reads is destroyed.
    std::unique_ptr<texpreload::Pool<TexPreloadJob>> tex_preload_pool_;
};

} // namespace nwii::runtime
