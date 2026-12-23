#include "title_paths.h"
// nxm1: Switch (libnx) entry point of a NativeU title. Mirrors the generated runner (project_generator.cpp
// runner_source) with the SDL window replaced by the deko3d presenter. Paths on the SD card:
//   sdmc:/switch/<title>/content/   the USER's own dump (code/ content/ meta/, update merged), never bundled
//   sdmc:/switch/<title>/env.txt    optional NWIIU_* settings, K=V per line
//   sdmc:/switch/<title>/save/      saves
//   sdmc:/switch/<title>/logs/                        log, stdout, self-captured frames
#include "nwiiu/analyzer/rpx.h"
#include "nwiiu/analyzer/target.h"
#include "nwiiu/recomp/runner_cli.h"
#include "runtime/latte_shader.h"
#include "runtime/machine.h"
#include "runtime/pad_script.h"
#include "runtime/wiiu_renderer.h"

#include <array>
#include "nx/bench.h"
#include "runtime/exec_counters.h"
#include "nx/nx_platform.h"
#include "runtime/fallback_log.h"
#include "runtime/frame_cost.h"
#include "runtime/thread_role.h"
#include <malloc.h>
#include "nx/nx_present.h"
#include "nx/soft_canvas.h"
#include "nx/sdl_nx.h"

#include <switch.h>
#include <arpa/inet.h>
#include <sys/stat.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

void register_recompiled_blocks(nwii::runtime::Executor& executor);

// profile_target() / profile_hooks(), cut from the generated main.cpp at configure time.
#include "nx_profile.inc"

namespace {
using namespace nwii;
using Clock = std::chrono::steady_clock;

// POSIX-style absolute paths: libnx resolves "/..." on the default device (sdmc), and std::filesystem
// treats them as absolute (a "sdmc:/" prefix would read as a relative first component).
constexpr const char* kRoot = NX_GAME_ROOT;

// Receives GX2 events on the guest thread; presents every swap of the TV scan buffer.
class NxRenderer {
public:
    explicit NxRenderer(runtime::CafeRuntime& cafe) : gx2_(cafe.gx2()) {
        gx2_.attach_event_callback(this, &NxRenderer::on_event_thunk);
        t0_ = Clock::now();
    }
    uint64_t swaps() const { return swaps_.load(std::memory_order_relaxed); }

private:
    static void on_event_thunk(void* self, runtime::Gx2Event event, const runtime::Gx2State& state) {
        static_cast<NxRenderer*>(self)->on_event(event, state);
    }

    void on_event(runtime::Gx2Event event, const runtime::Gx2State& state) {
        if (event != runtime::Gx2Event::swap_scan_buffers) return;
        const uint64_t swap = swaps_.fetch_add(1, std::memory_order_relaxed) + 1;
        const auto& scan = state.tv_scan_buffer;
        bool have = false;
        if (scan.valid && scan.width != 0 && scan.height != 0) {
            pixels_.resize(size_t{scan.width} * scan.height * 4);
            have = gx2_.copy_scan_buffer(1, pixels_);
        }
        presenter_.present_rgba(have ? pixels_.data() : nullptr, have ? scan.width : 0, have ? scan.height : 0);
        if (swap == 1) {
            nx::log("nxm1: FIRST GX2 SWAP: tv scan valid=%d %ux%u fmt=0x%x addr=0x%08x copied=%d; deko3d presented slot",
                    scan.valid, scan.width, scan.height, scan.format, scan.address, have);
        }
        if (have && (swap == 1 || swap == 60 || swap == 300 || swap % 1200 == 0)) {
            char path[96];
            std::snprintf(path, sizeof path, NX_GAME_LOG "/scan_%05llu.ppm", static_cast<unsigned long long>(swap));
            const bool ok = nx::write_ppm(path, pixels_.data(), scan.width, scan.height, 2);
            std::vector<uint8_t> back;
            const bool rb = presenter_.read_back(back);
            uint64_t sum = 0;
            for (size_t i = 0; i < pixels_.size(); i += 4) sum += pixels_[i] + pixels_[i + 1] + pixels_[i + 2];
            nx::log("nxm1: capture swap=%llu scan_ppm=%s mean=%.1f presented_readback=%s centre=%u,%u,%u",
                    static_cast<unsigned long long>(swap), ok ? "ok" : "fail",
                    pixels_.empty() ? 0.0 : double(sum) / double(pixels_.size() / 4 * 3), rb ? "ok" : "fail",
                    rb ? back[(360 * 1280 + 640) * 4] : 0, rb ? back[(360 * 1280 + 640) * 4 + 1] : 0,
                    rb ? back[(360 * 1280 + 640) * 4 + 2] : 0);
        }
        if (swap % 60 == 0) {
            const double s = std::chrono::duration<double>(Clock::now() - t0_).count();
            const auto w = nx::window_stats();
            const auto m = nx::memory_totals();
            nx::log("nxm1: swap=%llu t=%.1fs fps=%.1f mem used=%llu/%llu MiB window=%llu MiB",
                    static_cast<unsigned long long>(swap), s, s > 0 ? double(swap) / s : 0.0,
                    static_cast<unsigned long long>(m.used >> 20), static_cast<unsigned long long>(m.total >> 20),
                    static_cast<unsigned long long>(w.committed_bytes >> 20));
        }
    }

    runtime::Gx2Runtime& gx2_;
    nx::Presenter presenter_;
    std::vector<uint8_t> pixels_;
    std::atomic<uint64_t> swaps_{0};
    Clock::time_point t0_;
};

// nxm2: self-capture of the presented picture (deko3d read-back of the swapchain image, never a desktop
// screenshot) at fixed present counts, plus per-60-present GPU stats.
class GpuCapture {
public:
    void step() {
        const uint64_t n = nx_sdl_presents();
        if (n == last_) return;
        last_ = n;
        if (n % 60 == 0 || n == 1) {
            const auto g = nx_sdl_gpu_stats();
            const double s = std::chrono::duration<double>(Clock::now() - t0_).count();
            const uint64_t draws = g.draws - last_draws_;
            const uint64_t frames = n - last_n_;
            last_draws_ = g.draws;
            last_n_ = n;
            nx::log("nxm2: present=%llu t=%.1fs fps=%.1f draws/frame=%.1f passes=%llu pipelines=%llu failed=%llu "
                    "shaders=%llu misses=%llu textures=%lld submits=%llu qerr=%llu dispatches=%llu",
                    static_cast<unsigned long long>(n), s, s > 0 ? double(n) / s : 0.0,
                    frames ? double(draws) / double(frames) : 0.0, static_cast<unsigned long long>(g.passes),
                    static_cast<unsigned long long>(g.pipelines), static_cast<unsigned long long>(g.pipelines_failed),
                    static_cast<unsigned long long>(g.shaders_loaded), static_cast<unsigned long long>(g.shader_misses),
                    static_cast<long long>(g.textures), static_cast<unsigned long long>(g.submits),
                    static_cast<unsigned long long>(g.queue_errors), static_cast<unsigned long long>(g.dispatches));
        }
        if (n % 60 == 0) {
            uint64_t deferred = 0, flushed = 0, direct = 0, readbacks = 0;
            nx_sdl_present_counts(&deferred, &flushed, &direct, &readbacks);
            const auto g = nx_sdl_gpu_stats();
            nx::log("nxpresent: present=%llu scan_deferred=%llu flushed=%llu direct_presents=%llu scan_readbacks=%llu "
                    "gpu_downloads=%llu idle_waits=%llu",
                    static_cast<unsigned long long>(n), static_cast<unsigned long long>(deferred),
                    static_cast<unsigned long long>(flushed), static_cast<unsigned long long>(direct),
                    static_cast<unsigned long long>(readbacks), static_cast<unsigned long long>(g.downloads),
                    static_cast<unsigned long long>(g.idle_waits));
        }
        // nxspeed2: + the pad script's progress-relative CAPTURE points (logged PAD-CAPTURE id=.. swap=n)
        static const bool default_capture = [] {
            const char* v = std::getenv("NWIIU_NX_DEFAULT_CAPTURE");
            return !v || v[0] != '0';
        }();
        if ((default_capture && (n == 1 || n == 60 || n == 300 || n % 600 == 0)) || is_listed(n) ||
            runtime::pad_script_capture_at(static_cast<uint32_t>(n)) >= 0) {
            std::vector<uint8_t> back;
            if (nx_sdl_read_back(back) && back.size() >= size_t{1280} * 720 * 4) {
                char path[96];
                std::snprintf(path, sizeof path, NX_GAME_LOG "/frame_%05llu.ppm", static_cast<unsigned long long>(n));
                const bool ok = nx::write_ppm(path, back.data(), 1280, 720, 1);
                uint64_t sum = 0;
                for (size_t i = 0; i < back.size(); i += 4) sum += back[i] + back[i + 1] + back[i + 2];
                nx::log("nxm2: capture present=%llu ppm=%s mean=%.1f centre=%u,%u,%u",
                        static_cast<unsigned long long>(n), ok ? "ok" : "fail",
                        double(sum) / double(back.size() / 4 * 3), back[(360 * 1280 + 640) * 4],
                        back[(360 * 1280 + 640) * 4 + 1], back[(360 * 1280 + 640) * 4 + 2]);
            }
        }
    }

private:
    // NWIIU_NX_CAPTURE=a,b,c: extra present counts to capture.
    static bool is_listed(uint64_t n) {
        const char* v = std::getenv("NWIIU_NX_CAPTURE");
        if (!v) return false;
        for (const char* p = v; *p;) {
            char* end = nullptr;
            const unsigned long long x = std::strtoull(p, &end, 10);
            if (end == p) break;
            if (x == n) return true;
            p = *end ? end + 1 : end;
        }
        return false;
    }
    uint64_t last_{0}, last_draws_{0}, last_n_{0};
    Clock::time_point t0_{Clock::now()};
};

std::atomic<int> g_exit_code{0};

void run_title(void*) {
    try {
        {
            // nxspeed: with the live render thread (NWIIU_RENDER_THREAD=1, NWIIU_HOST_THREADS=0) this thread consumes
            // the render ring and Machine::run starts the guest on its own (guest-role) thread; otherwise this
            // thread runs the guest itself.
            const char* rt = std::getenv("NWIIU_RENDER_THREAD");
            const char* ht = std::getenv("NWIIU_HOST_THREADS");
            const bool live = rt != nullptr && (std::strcmp(rt, "1") == 0 || std::strcmp(rt, "on") == 0) &&
                              (ht == nullptr || std::atoi(ht) == 0);
            runtime::threadrole::apply(live ? runtime::threadrole::Role::render : runtime::threadrole::Role::guest);
            nx::log("nxspeed: render thread %s", live ? "on (this thread renders, guest on its own thread)" : "off");
        }
        nwiiu::recomp::RunnerOptions options;
        options.input = std::string(kRoot) + "/content/code/" NX_GAME_RPX;
        if (const char* rpx = std::getenv("NWIIU_NX_RPX")) options.input = rpx;
        options.title_root = std::filesystem::path(options.input).parent_path().parent_path();
        options.save_root = std::string(kRoot) + "/save";
        options.max_instructions = ~uint64_t{0};
        const uint64_t exit_swap = std::getenv("NWIIU_EXIT_SWAP") ? std::strtoull(std::getenv("NWIIU_EXIT_SWAP"), nullptr, 10) : 0;

        nx::log("nxm1: loading %s", options.input.c_str());
        const auto target = profile_target();
        nx::log("nx: target=%s v%u expected_rpx=%s", target.title_id.c_str(),
                unsigned(target.title_version), target.sha256.c_str());
        auto rpx = nwiiu::analyzer::load_rpx(options.input, target);
        nx::log("nxm1: rpx loaded; making execution image");
        auto image = runtime::make_execution_image(rpx);
        runtime::Machine machine(image, options.title_root, options.save_root, options.shared_font, profile_hooks());
        register_recompiled_blocks(machine.executor());
        auto m = nx::memory_totals();
        nx::log("nxm1: machine ready, registration complete; mem used=%llu/%llu MiB",
                static_cast<unsigned long long>(m.used >> 20), static_cast<unsigned long long>(m.total >> 20));
        // nxm2: NWIIU_NX_RENDER=gpu (default) runs NativeU's own renderer (wiiu_renderer.h) on the SDL3 shim
        // (SDL_GPU -> deko3d); =scan keeps the M1 path (guest scan buffer copied to the presenter).
        const char* render_mode = std::getenv("NWIIU_NX_RENDER");
        const bool gpu = render_mode == nullptr || std::strcmp(render_mode, "scan") != 0;
        std::unique_ptr<NxRenderer> scan_display;
        std::unique_ptr<runtime::WiiURenderer> gpu_display;
        if (gpu) {
            gpu_display = std::make_unique<runtime::WiiURenderer>(image, machine.cafe_runtime());
        } else {
            scan_display = std::make_unique<NxRenderer>(machine.cafe_runtime());
        }
        nx::log("nxm2: renderer=%s", gpu ? "gpu (wiiu_renderer + deko3d SDL_GPU shim)" : "scan (M1)");
        // nxm2b: the renderer's built-in GLSL (view/copy helpers, not game shaders) goes through the same offline
        // SPIR-V lookup as Latte stages. Ask for all of them once so a miss is dumped to sdmc:/switch/<title>/logs/glsl on the
        // first run (NWIIU_NX_BUILTINS=1 is a bring-up default; a miss is logged, never fatal).
        if (const char* b = std::getenv("NWIIU_NX_BUILTINS"); b != nullptr && b[0] == '1') {
            int ok = 0, missing = 0;
            const auto want = [&](const char* name, auto&& make) {
                try {
                    const auto t = make();
                    ++ok;
                    (void)t;
                } catch (const std::exception&) {
                    ++missing;
                    nx::log("nxm2b: built-in shader %s has no offline SPIR-V yet (GLSL dumped)", name);
                }
            };
            want("depth view", [] { return runtime::latte_depth_view_translation(); });
            want("rgba8 view", [] { return runtime::latte_rgba8_view_translation(false); });
            want("rgba8 view srgb", [] { return runtime::latte_rgba8_view_translation(true); });
            want("depth bits view", [] { return runtime::latte_depth_bits_view_translation(); });
            nx::log("nxm2b: built-in shaders ok=%d missing=%d", ok, missing);
        }
#ifdef NWIIU_NX_TRANSLATOR_STAMP
        nx::log("nxm2b: translator stamp %s (must equal the Mac cache's)", NWIIU_NX_TRANSLATOR_STAMP);
#endif
        if (const char* t = std::getenv("NWIIU_NX_ALLOCTRACK"); t != nullptr && t[0] == '1') nx::alloc_track_enable();
        auto swaps = [&]() -> uint64_t { return gpu ? nx_sdl_presents() : scan_display->swaps(); };
        GpuCapture capture;

        runtime::ExecutionStop stop;
        uint64_t executed = 0;
        auto last_beat = Clock::now();
        // nxperf: NWIIU_BENCH=<tag> -> sdmc:/switch/<title>/logs/bench.csv rows (see nx/bench.h); ticks are 19.2 MHz CNTPCT.
        const char* bench_tag = std::getenv("NWIIU_BENCH");
        const uint64_t bench_every = std::getenv("NWIIU_BENCH_EVERY") ? std::strtoull(std::getenv("NWIIU_BENCH_EVERY"), nullptr, 10) : 300;
        std::FILE* bench_file = nullptr;
        nx::bench::Window bw;
        uint64_t bench_fp = nx::bench::kFnvOffset, bench_last_swap = 0, bench_t_run = 0, bench_t_present = 0;
        uint64_t bench_start_tick = armGetSystemTick(), bench_last_exec = 0, bench_last_disp = 0, bench_last_fb = 0;
        uint64_t bench_last_draw_ns = runtime::framecost::draw_ns_monotonic().load();
        int64_t bench_last_wait_ns = 0;
        std::array<uint64_t, runtime::execcount::kExitCount> bench_last_exits{};
        uint64_t bench_last_dk_cmds = 0, bench_last_ubytes = 0, bench_last_upush = 0, bench_last_ubind = 0,
                 bench_last_draws_gpu = 0, bench_last_pskip = 0;
        const auto ticks_ms = [](uint64_t t) { return static_cast<double>(t) * 1000.0 / static_cast<double>(armGetSystemTickFreq()); };
        if (bench_tag != nullptr && bench_tag[0] != '\0' && bench_every > 0) {
            bench_file = std::fopen(NX_GAME_LOG "/bench.csv", "a");
            if (bench_file) { std::fprintf(bench_file, "%s\n", nx::bench::csv_header()); std::fflush(bench_file); }
            nx::log("nxperf: bench tag=%s every=%llu swaps", bench_tag, static_cast<unsigned long long>(bench_every));
        }
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        PadState exit_pad{};
        padInitializeDefault(&exit_pad);
        uint64_t last_buttons = 0;
        unsigned input_lines = 0;
        auto next_poll = Clock::now();
        while (appletMainLoop()) {
            if (Clock::now() >= next_poll) {
                next_poll = Clock::now() + std::chrono::milliseconds(50);
                padUpdate(&exit_pad);
                constexpr uint64_t quit = HidNpadButton_Plus | HidNpadButton_Minus;
                const uint64_t held = padGetButtons(&exit_pad);
                if (held != last_buttons && input_lines++ < 32)
                    nx::log("nx: HID tick=%llu present=%llu buttons=%llx",
                            (unsigned long long)armGetSystemTick(), (unsigned long long)swaps(),
                            (unsigned long long)held);
                last_buttons = held;
                if ((held & quit) == quit) {
                    nx::log("nx: exit chord");
                    stop.category = runtime::StopCategory::guest_exit;
                    break;
                }
            }
            const uint64_t tk0 = armGetSystemTick();
            stop = machine.run(1'000'000, runtime::kSchedulerQuantum);
            const uint64_t tk1 = armGetSystemTick();
            executed += stop.instruction_count;
            if (gpu) {
                if (!gpu_display->pump_events()) break;
                capture.step();
            }
            if (bench_file) {
                bench_t_run += tk1 - tk0;
                bench_t_present += armGetSystemTick() - tk1;
                const uint64_t sw = swaps();
                if (sw >= bench_last_swap + bench_every) {
                    const uint64_t now_tick = armGetSystemTick();
                    const uint64_t draw_ns = runtime::framecost::draw_ns_monotonic().load();
                    bw.swap_end = sw;
                    bw.frames = sw - bench_last_swap;
                    bw.wall_ms = ticks_ms(now_tick - bench_start_tick);
                    bw.guest_ms = ticks_ms(bench_t_run);
                    // nxspeed: live render thread: guest_ms = the guest thread's own time in run(); the caller's
                    // wall time in run() (guest and render overlapped) goes to the nxspeed line as run_wall_ms
                    static uint64_t last_coop_ns = 0;
                    const uint64_t coop_ns = machine.coop_guest_ns();
                    const double run_wall_ms = bw.guest_ms;
                    if (coop_ns != 0) bw.guest_ms = static_cast<double>(coop_ns - last_coop_ns) / 1e6;
                    last_coop_ns = coop_ns;
                    bw.present_ms = ticks_ms(bench_t_present);
                    bw.draw_ms = static_cast<double>(draw_ns - bench_last_draw_ns) / 1e6;
                    bw.instructions = executed - bench_last_exec;
                    bw.dispatches = machine.executor().native_dispatch_count() - bench_last_disp;
                    bw.fallbacks = machine.executor().native_fallback_count() - bench_last_fb;
                    {  // nxcount
                        const int64_t wns = machine.cafe_runtime().gx2().pace_wait_ns_total();
                        bw.wait_ms = static_cast<double>(wns - bench_last_wait_ns) / 1e6;
                        bench_last_wait_ns = wns;
                        auto& g = runtime::execcount::global();
                        for (unsigned i = 0; i < 6; ++i) {
                            const uint64_t v = g.exits[i].load(std::memory_order_relaxed);
                            bw.exits[i] = v - bench_last_exits[i];
                            bench_last_exits[i] = v;
                        }
                        {   // interp steps = the kOther bucket
                            const uint64_t v = g.exits[runtime::execcount::kOther].load(std::memory_order_relaxed);
                            bw.exits[6] = v - bench_last_exits[runtime::execcount::kOther];
                            bench_last_exits[runtime::execcount::kOther] = v;
                        }
                        bw.threads = nx::bench::format_threads(g.threads.take(), bw.frames);
                        const auto gs = nx_sdl_gpu_stats();
                        bw.dk_cmds = gs.dk_cmds - bench_last_dk_cmds; bench_last_dk_cmds = gs.dk_cmds;
                        bw.uniform_bytes = gs.uniform_bytes - bench_last_ubytes; bench_last_ubytes = gs.uniform_bytes;
                        bw.uniform_pushes = gs.uniform_pushes - bench_last_upush; bench_last_upush = gs.uniform_pushes;
                        bw.ubo_binds = gs.ubo_binds - bench_last_ubind; bench_last_ubind = gs.ubo_binds;
                        bw.draws = gs.draws - bench_last_draws_gpu; bench_last_draws_gpu = gs.draws;
                        bw.pipeline_skips = gs.pipeline_skips - bench_last_pskip; bench_last_pskip = gs.pipeline_skips;
                    }
                    const std::string line = nx::bench::row(bench_tag, bw, bench_fp);
                    std::fprintf(bench_file, "%s\n", line.c_str());
                    std::fflush(bench_file);
                    nx::log("nxperf: %s", line.c_str());
                    {
                        // nxspeed: host-independent present/composite counters per frame of this window
                        static nx::soft::Stats last_soft{};
                        static uint64_t last_downloads = 0, last_draws = 0;
                        const nx::soft::Stats now = nx::soft::g_stats;
                        const auto gst = nx_sdl_gpu_stats();
                        const double fr = bw.frames ? double(bw.frames) : 1.0;
                        nx::log("nxspeed: %s swap=%llu soft_kpx_f sampled=%.1f copy=%.1f cleared=%.1f clear_skipped=%.1f "
                                "downloads_f=%.2f gpu_draws_f=%.1f run_wall_ms_f=%.2f coop=%d",
                                bench_tag, static_cast<unsigned long long>(sw),
                                double(now.sampled_px - last_soft.sampled_px) / fr / 1000.0,
                                double(now.copy_px - last_soft.copy_px) / fr / 1000.0,
                                double(now.cleared_px - last_soft.cleared_px) / fr / 1000.0,
                                double(now.clear_skipped_px - last_soft.clear_skipped_px) / fr / 1000.0,
                                double(gst.downloads - last_downloads) / fr, double(gst.draws - last_draws) / fr,
                                run_wall_ms / fr, coop_ns != 0 ? 1 : 0);
                        // nxspeed2: GPU round trips per frame (NWIIU_NX_ASYNC_SUBMIT)
                        static NxGpuStats last_w{};
                        nx::log("nxspeed2: %s swap=%llu submits_f=%.1f idle_waits_f=%.2f fence_waits_f=%.2f "
                                "sdl_fence_waits_f=%.2f map_waits_f=%.2f inflight_max=%llu cycle_allocs=%llu",
                                bench_tag, static_cast<unsigned long long>(sw),
                                double(gst.submits - last_w.submits) / fr, double(gst.idle_waits - last_w.idle_waits) / fr,
                                double(gst.fence_waits - last_w.fence_waits) / fr,
                                double(gst.sdl_fence_waits - last_w.sdl_fence_waits) / fr,
                                double(gst.map_waits - last_w.map_waits) / fr,
                                static_cast<unsigned long long>(gst.inflight_max),
                                static_cast<unsigned long long>(gst.cycle_allocs));
                        last_w = gst;
                        last_soft = now;
                        last_downloads = gst.downloads;
                        last_draws = gst.draws;
                    }
                    bench_last_swap = sw; bench_start_tick = now_tick; bench_t_run = bench_t_present = 0;
                    bench_last_exec = executed; bench_last_draw_ns = draw_ns;
                    bench_last_disp = machine.executor().native_dispatch_count();
                    bench_last_fb = machine.executor().native_fallback_count();
                }
            }
            if (Clock::now() - last_beat > std::chrono::seconds(5)) {
                last_beat = Clock::now();
                runtime::fallback_log::dump_now();  // nxperf: NWIIU_FALLBACK_LOG, rewritten every beat (a crash keeps it)
                m = nx::memory_totals();
                const struct mallinfo mi = mallinfo();
                static unsigned long long last_dump_heap = 0;
                const auto gs = nx_sdl_gpu_stats();
                nx::log("nxm4: heap arena=%u MiB free_in_arena=%u MiB window_committed=%llu MiB",
                        static_cast<unsigned>(mi.arena) >> 20, static_cast<unsigned>(mi.fordblks) >> 20,
                        static_cast<unsigned long long>(nx::window_stats().committed_bytes >> 20));
                nx::log("nxm4: pools MiB reserved/live img=%llu/%llu buf=%llu/%llu host=%llu/%llu code=%llu",
                        (unsigned long long)gs.image_reserved_mib, (unsigned long long)gs.image_live_mib,
                        (unsigned long long)gs.buffer_reserved_mib, (unsigned long long)gs.buffer_live_mib,
                        (unsigned long long)gs.host_reserved_mib, (unsigned long long)gs.host_live_mib,
                        (unsigned long long)gs.code_reserved_mib);
                if (static_cast<unsigned long long>(static_cast<unsigned>(mi.uordblks)) >> 20 >= last_dump_heap + 24) {
                    last_dump_heap = static_cast<unsigned long long>(static_cast<unsigned>(mi.uordblks)) >> 20;
                    nx::alloc_track_dump(8);
                }
                nx::log("nxm1: beat instr=%llu swaps=%llu native=%llu fallback=%llu used=%llu MiB heap_in_use=%llu MiB",
                        static_cast<unsigned long long>(executed), static_cast<unsigned long long>(swaps()),
                        static_cast<unsigned long long>(machine.executor().native_dispatch_count()),
                        static_cast<unsigned long long>(machine.executor().native_fallback_count()),
                        static_cast<unsigned long long>(m.used >> 20),
                        static_cast<unsigned long long>(static_cast<unsigned>(mi.uordblks)) >> 20);
            }
            if (stop.category != runtime::StopCategory::instruction_budget) break;
            if (exit_swap != 0 && swaps() >= exit_swap) {
                nx::log("nxm1: NWIIU_EXIT_SWAP %llu reached", static_cast<unsigned long long>(exit_swap));
                break;
            }
        }
        stop.instruction_count = executed;
        nx::log("nxm1: stop: %s", nwiiu::recomp::format_stop(stop).c_str());
        if (bench_file) std::fclose(bench_file);
        const auto samples = nx_sdl_take_samples();
        if (!samples.empty()) {
            if (FILE* f = std::fopen(NX_GAME_LOG "/presents.csv", "w")) {
                std::fprintf(f, "present,begin_tick,end_tick,direct,hz,trial,cmds,binds_saved,pushes_saved,bytes_saved,bytes_written\n");
                for (const auto& row : samples)
                    std::fprintf(f, "%llu,%llu,%llu,%u,%llu,%c,%llu,%llu,%llu,%llu,%llu\n", (unsigned long long)row.ordinal,
                            (unsigned long long)row.begin_tick, (unsigned long long)row.end_tick,
                            unsigned(row.direct), (unsigned long long)armGetSystemTickFreq(), row.trial,
                            (unsigned long long)row.commands, (unsigned long long)row.binds_saved,
                            (unsigned long long)row.pushes_saved, (unsigned long long)row.bytes_saved,
                            (unsigned long long)row.bytes_written);
                std::fclose(f);
            }
        }
        const auto stats = nx_sdl_gpu_stats();
        nx::log("nx: present=%llu sampled=%zu failed_pipelines=%llu shader_misses=%llu queue_errors=%llu",
                (unsigned long long)swaps(), samples.size(), (unsigned long long)stats.pipelines_failed,
                (unsigned long long)stats.shader_misses, (unsigned long long)stats.queue_errors);
        g_exit_code = (stop.category == runtime::StopCategory::guest_exit ||
                       stop.category == runtime::StopCategory::instruction_budget) ? 0 : 3;
    } catch (const std::exception& error) {
        nx::log("nxm1: ERROR %s", error.what());
        g_exit_code = 2;
    }
}
}  // namespace

int main(int, char**) {
    mkdir("sdmc:" NX_GAME_ROOT, 0777);
    mkdir(NX_GAME_LOG, 0777);
    std::freopen(NX_GAME_LOG "/stdout.txt", "w", stdout);
    std::freopen(NX_GAME_LOG "/stderr.txt", "w", stderr);
    nx::log_open(NX_GAME_LOG "/title_log.txt");
    nx::log("nx: run=%016llx tick_hz=%llu", (unsigned long long)armGetSystemTick(),
            (unsigned long long)armGetSystemTickFreq());
    // nxperf: USB-C log stream for a Switch that is never on a network (laptop reader: tools/nxusb_log.py).
    if (const char* u = std::getenv("NWIIU_NX_USBLOG"); u != nullptr && u[0] == '1') {
        nx::log("nxperf: usb log channel %s", nx::log_usb_start() ? "started" : "FAILED (usbComms)");
    }
    // nxperf: launched by `nxlink -s <nro>` (hbmenu netloader): stdout/stderr go to the laptop over Wi-Fi and every
    // log line is echoed there; the log file on the SD card is written either way.
    if (__nxlink_host.s_addr != 0 && __nxlink_host.s_addr != INADDR_NONE && R_SUCCEEDED(socketInitializeDefault())) {
        if (nxlinkStdio() >= 0) nx::log_echo(true);
    }
    // env.txt was read by the priority-101 constructor (nx_platform.cpp), before the profile constructor.
    const int env = nx::early_env_lines();
    if (const char* p = std::getenv("NWIIU_PROFILE")) {
        nx::log("nxm2: NWIIU_PROFILE=%s NWIIU_DL_PATCH_SHADERS=%s (profile applied at start-up)", p,
                std::getenv("NWIIU_DL_PATCH_SHADERS") ? std::getenv("NWIIU_DL_PATCH_SHADERS") : "(unset)");
    }
    const auto m = nx::memory_totals();
    nx::log("nxm1: NativeU on Horizon, build " __DATE__ " " __TIME__ "; env lines=%d; mem total=%llu MiB used=%llu MiB "
            "alias=%llu MiB sysres=%llu KiB",
            env, static_cast<unsigned long long>(m.total >> 20), static_cast<unsigned long long>(m.used >> 20),
            static_cast<unsigned long long>(m.alias_region >> 20),
            static_cast<unsigned long long>(m.system_resource >> 10));
    nx::install_thread_roles();  // nxspeed: NWIIU_NX_CORES
    // The guest runs on its own thread with a large stack: recompiled code nests host calls deeply.
    Thread thread;
    const size_t stack = size_t{16} << 20;
    Result rc = threadCreate(&thread, run_title, nullptr, nullptr, stack, 0x2C, -2);
    if (R_SUCCEEDED(rc)) rc = threadStart(&thread);
    if (R_FAILED(rc)) {
        nx::log("nxm1: threadCreate failed 0x%x", rc);
        return 1;
    }
    threadWaitForExit(&thread);
    threadClose(&thread);
    nx::log("nxm1: NXDONE exit=%d", g_exit_code.load());
    nx::log_close();
    return g_exit_code.load();
}
