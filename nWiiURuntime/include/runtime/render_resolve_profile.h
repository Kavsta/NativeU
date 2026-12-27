#pragma once
// nxresolve0 (fablesplit step 0) NWIIU_NX_RESOLVE_AHEAD=profile (default off, needs NWIIU_RENDER_THREAD=1):
// counters only, no thread and no behaviour change. Each gpu_draw is split at the S1 / S2 boundary of the two-stage
// design: S1 = shader + geometry lookup + vertex decode / index expand (and every early-out before it), S2 = targets,
// textures, uniforms, raster, draw. One line per 300 swaps next to RT-STATS:
//   resolve: swap= mode=profile cmds/f= draws/f= helper/f=0 ... s1_ms/f= s2_ms/f= busy_ms/f= render_ms/f= main_ms/f=
// s1/s2/busy are wall time (steady_clock); render/main are thread CPU time (-1: no baseline yet). Go rule for step 1:
// s1_ms/f >= 25 at ~500 draws and render_ms/f >= main_ms/f - 5.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#if defined(__SWITCH__)
// The libnx sub-headers have no extern "C" guard of their own (only <switch.h> adds it). Included bare, ahead of
// <switch.h>, they gave svcSleepThread / threadCreate C++ linkage and nx_main.cpp did not link.
extern "C" {
#include <switch/arm/counter.h>
#include <switch/kernel/svc.h>
#include <switch/kernel/thread.h>
#include <switch/result.h>
}
#endif

namespace nwii::runtime::resolveprof {

// Only "profile" exists (step 0). Every other value is off.
inline bool parse_profile(const char* value) { return value != nullptr && std::strcmp(value, "profile") == 0; }

// CPU time of the calling thread; 0 when the host cannot tell.
inline uint64_t thread_cpu_ns() {
#if defined(__SWITCH__)
    uint64_t ticks = 0;
    if (R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, threadGetCurHandle(), ~0ull))) return 0;
    return armTicksToNs(ticks);
#elif defined(CLOCK_THREAD_CPUTIME_ID)
    timespec t{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) != 0) return 0;
    return static_cast<uint64_t>(t.tv_sec) * 1000000000ull + static_cast<uint64_t>(t.tv_nsec);
#else
    return 0;
#endif
}

class Profile {
public:
    static constexpr double kFrames = 300.0;  // the RT-STATS window

    // Render thread. split == 0: the draw returned before the boundary, all of it is S1.
    void add_draw(uint64_t start_ns, uint64_t split_ns, uint64_t end_ns) {
        ++draws_;
        s1_ns_ += (split_ns != 0 ? split_ns : end_ns) - start_ns;
        if (split_ns != 0) s2_ns_ += end_ns - split_ns;
    }

    // Guest (main) thread, at each swap record: its CPU clock so far.
    void sample_main(uint64_t cpu_ns, uint64_t thread) {
        main_thread_.store(thread, std::memory_order_relaxed);
        main_cpu_ns_.store(cpu_ns, std::memory_order_relaxed);
    }

    // Render thread, at the window's last swap. render_cpu_ns = this thread's CPU clock. Resets the window.
    std::string window(uint64_t swap, uint64_t commands, uint64_t busy_ns, uint64_t render_cpu_ns) {
        const uint64_t main_cpu = main_cpu_ns_.load(std::memory_order_relaxed);
        const uint64_t main_thread = main_thread_.load(std::memory_order_relaxed);
        const auto per_frame_ms = [](uint64_t ns) { return static_cast<double>(ns) / kFrames / 1e6; };
        // -1: first window, no clock, or the swap moved to another host thread.
        const auto cpu = [&](uint64_t now, uint64_t prev, bool same) {
            return same && prev != 0 && now >= prev ? per_frame_ms(now - prev) : -1.0;
        };
        char line[480];
        std::snprintf(line, sizeof line,
                      "resolve: swap=%llu mode=profile cmds/f=%.1f draws/f=%.1f helper/f=0 self/f=%.1f pass/f=0 "
                      "redo/f=0 lead_avg=0 lead_max=0 baton_wait_us/f=0 s1_ms/f=%.2f s2_ms/f=%.2f "
                      "helper_idle_ms/f=0 bad=0 busy_ms/f=%.2f render_ms/f=%.2f main_ms/f=%.2f",
                      static_cast<unsigned long long>(swap), commands / kFrames, draws_ / kFrames, draws_ / kFrames,
                      per_frame_ms(s1_ns_), per_frame_ms(s2_ns_), per_frame_ms(busy_ns),
                      cpu(render_cpu_ns, prev_render_ns_, true),
                      cpu(main_cpu, prev_main_ns_, main_thread == prev_main_thread_));
        draws_ = s1_ns_ = s2_ns_ = 0;
        prev_render_ns_ = render_cpu_ns;
        prev_main_ns_ = main_cpu;
        prev_main_thread_ = main_thread;
        return line;
    }

private:
    uint64_t draws_{}, s1_ns_{}, s2_ns_{};
    uint64_t prev_render_ns_{}, prev_main_ns_{}, prev_main_thread_{};
    std::atomic<uint64_t> main_cpu_ns_{0}, main_thread_{0};
};

// One gpu_draw. Null profile (word off): one pointer test, no clock read.
class DrawScope {
public:
    explicit DrawScope(Profile* profile) : profile_(profile), start_(profile ? now() : 0) {}
    ~DrawScope() {
        if (profile_) profile_->add_draw(start_, split_, now());
    }
    DrawScope(const DrawScope&) = delete;
    DrawScope& operator=(const DrawScope&) = delete;
    void split() {
        if (profile_) split_ = now();
    }

private:
    static uint64_t now() {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    }
    Profile* profile_;
    uint64_t start_, split_{};
};

}  // namespace nwii::runtime::resolveprof
