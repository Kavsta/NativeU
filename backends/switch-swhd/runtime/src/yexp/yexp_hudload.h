// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base, licence TBD by USER) YEXP_HUD_LOAD=1: lines under the FPS counter with the load of each CPU core, the
// main / render / guest threads' busy time per frame, and the GPU's time per frame and clock. Default off; drawn only
// with the counter itself on (WWHD_FPS, on by default in this fork). Here the
// arithmetic and the text, free of libnx and deko3d (host test tools/swhdbase/test_hudload.cpp); the console side is
// yexp_hudload_switch.cpp and gfx/deko/backend.cpp.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace yexp::hud {

inline constexpr uint64_t kWindowNs = 500'000'000;  // the lines change twice a second
inline constexpr uint32_t kGpuSlots = 8;            // ring of timestamp pairs; more than the frames in flight

inline bool parse_on(const char* v) { return v && *v && atoi(v) != 0; }

// The slot of the `before`-th frame (from 0) holds our own reports only once the ring has gone round: the block's
// first contents are whatever the memory held.
inline bool slot_written(uint64_t before) { return before >= kGpuSlots; }

// A counter's advance; -1 when it went backwards. Right across a wrap of the 64-bit counter.
inline int64_t advance(uint64_t prev, uint64_t now) {
    const uint64_t d = now - prev;
    return d > (1ull << 62) ? -1 : int64_t(d);
}
// Busy share of a core in permille from its idle ticks and the system tick; -1 when the reading is unusable.
inline int busy_from_idle(uint64_t prevIdle, uint64_t idle, uint64_t prevTick, uint64_t tick) {
    const int64_t dt = advance(prevTick, tick), di = advance(prevIdle, idle);
    if (dt <= 0 || di < 0) return -1;
    return di >= dt ? 0 : int((double(dt - di) * 1000.0) / double(dt) + 0.5);
}
// The same from the ticks our own threads ran on the core (the fallback)
inline int busy_from_run(uint64_t prevRun, uint64_t run, uint64_t prevTick, uint64_t tick) {
    const int64_t dt = advance(prevTick, tick), dr = advance(prevRun, run);
    if (dt <= 0 || dr < 0) return -1;
    return dr >= dt ? 1000 : int((double(dr) * 1000.0) / double(dt) + 0.5);
}
// Half the old value, half the new; a missing side (< 0) takes the other.
inline double smooth(double prev, double sample) {
    if (sample < 0) return prev;
    return prev < 0 ? sample : prev + 0.5 * (sample - prev);
}
// A GPU timestamp pair: false when either report was not written or time went backwards.
inline bool gpu_span(uint64_t start, uint64_t end, uint64_t& ticks) {
    if (!start || !end || end < start) return false;
    ticks = end - start;
    return true;
}
// GPU time of a frame against the frame's time, in percent, at most 100; -1 without both.
inline double gpu_percent(double gpuMs, double frameMs) {
    if (gpuMs < 0 || frameMs <= 0) return -1;
    const double p = 100.0 * gpuMs / frameMs;
    return p > 100.0 ? 100.0 : p;
}

// What the render thread gathers between two updates of the lines
struct Window {
    uint64_t startNs = 0;
    uint32_t frames = 0, gpuFrames = 0;
    double gpuMs = 0;
    void frame() { frames++; }
    void gpu(double ms) {
        gpuFrames++;
        gpuMs += ms;
    }
    bool due(uint64_t now) const { return frames && now - startNs >= kWindowNs; }
    double frame_ms(uint64_t now) const { return frames ? double(now - startNs) / 1e6 / double(frames) : -1; }
    double gpu_ms() const { return gpuFrames ? gpuMs / double(gpuFrames) : -1; }
    void restart(uint64_t now) { *this = Window{now, 0, 0, 0}; }
};

// The values shown; < 0 = not available
struct Values {
    double core[4] = {-1, -1, -1, -1};  // percent
    bool coreFallback = false;          // our own threads only (no idle tick counter)
    double mainMs = -1, renderMs = -1, guestMs = -1;
    double gpuPct = -1, gpuMs = -1;
    double gpuMhz = -1;
    double gpuUtilPct = -1;  // the hardware's own load counter
};

inline std::string number(const char* fmt, double v) {
    if (v < 0) return "-";
    char b[32];
    snprintf(b, sizeof b, fmt, v);
    return b;
}
// Characters of the overlay's font only: capitals, digits, % . : - / and space
inline std::vector<std::string> lines(const Values& v) {
    std::vector<std::string> out;
    std::string s = v.coreFallback ? "CPU OWN" : "CPU";
    for (int i = 0; i < 4; i++) {
        if (i == 3 && v.core[i] < 0) break;  // core 3 only when the program may use it
        s += " " + std::to_string(i) + ":" + number("%.0f%%", v.core[i]);
    }
    out.push_back(s);
    out.push_back("MAIN " + number("%.1f", v.mainMs) + " RT " + number("%.1f", v.renderMs) + " GST " +
                  number("%.1f", v.guestMs) + " MS");
    s = "GPU " + number("%.0f%%", v.gpuPct) + " " + number("%.1fMS", v.gpuMs) + " " + number("%.0fMHZ", v.gpuMhz);
    out.push_back(s);
    if (v.gpuUtilPct >= 0) out.push_back("GPU UTIL " + number("%.0f%%", v.gpuUtilPct));
    return out;
}

#ifdef __SWITCH__
// yexp_hudload_switch.cpp. enabled(): YEXP_HUD_LOAD=1, read once.
bool enabled();
void start();                 // the sampler threads (first overlay frame)
void stop();                  // before the program leaves: the threads joined
void fill(Values& v);         // cores, clock, hardware load: what the sampler threads last read
#endif
}  // namespace yexp::hud
