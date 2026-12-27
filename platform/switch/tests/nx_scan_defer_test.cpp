// nxpresent: the GPU-direct present rule (nx/scan_defer.h) on synthetic pictures. A model renderer replays the
// per-swap composite eagerly (soft draw) and deferred (pending copy, flushed or presented directly); the window
// pictures must match, and a swap with no overlay must end as a direct GPU present.
#undef NDEBUG
#include "nx/scan_defer.h"

#include <cstdio>
#include <cstdlib>

using namespace nwii::nx;
using namespace nwii::nx::soft;

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

static Image make_scan(int w, int h, int seed) {
    Image i;
    i.resize(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t* p = i.at(x, y);
            p[0] = uint8_t(x * 7 + seed);
            p[1] = uint8_t(y * 13 + seed * 3);
            p[2] = uint8_t((x ^ y) + seed);
            p[3] = 255;
        }
    return i;
}

// The shim: lazy clear + deferred scan copy over a window canvas; scan_cpu = what a GPU readback would return.
struct Model {
    Image window;
    scandefer::Defer defer;
    bool clear_pending{false};
    uint64_t gpu_presents{0}, readbacks{0};
    Image presented;  // what reached the screen
    void flush_clear() {
        if (clear_pending) { clear(window, {0, 0, 0, 1}); clear_pending = false; }
    }
    void flush_scan(const Image& scan_cpu) {
        scandefer::Pending p;
        if (!defer.take(p)) return;
        ++readbacks;
        flush_clear();
        draw_texture(window, scan_cpu, p.s, p.d, p.linear, p.mod, p.mode, full_clip(window));
    }
    void clear_window() { flush_scan(window); clear_pending = true; }
    void copy_scan(const Image& scan, const Rect& s, const Rect& d, Color mod, Blend mode) {
        if (scandefer::deferrable(window.w, window.h, scan.w, scan.h, s, d, mod, mode, full_clip(window), true)) {
            clear_pending = false;  // dead clear: the copy covers every pixel
            defer.set({&scan, s, d, true, mod, mode});
            return;
        }
        flush_clear();
        draw_texture(window, scan, s, d, true, mod, mode, full_clip(window));
    }
    void overlay(const Image& scan_cpu) {
        flush_scan(scan_cpu);
        flush_clear();
        fill_rect(window, {10, 10, 20, 6}, {1, 0, 0, 1}, Blend::none, full_clip(window));
    }
    void present(const Image& scan_cpu) {
        if (defer.take_for_present()) {
            ++gpu_presents;
            presented = scan_cpu;  // the GPU image is the picture
            return;
        }
        flush_clear();
        presented = window;
    }
};

int main() {
    const int W = 64, H = 36;
    const Image scan = make_scan(W, H, 5);
    const Rect full_s{0, 0, float(W), float(H)}, full_d{0, 0, float(W), float(H)};

    // rule: deferrable only for the exact opaque whole-window 1:1 copy
    const Clip clip{0, 0, W, H};
    CHECK(scandefer::deferrable(W, H, W, H, full_s, full_d, {}, Blend::none, clip, true));
    CHECK(!scandefer::deferrable(W, H, W, H, full_s, full_d, {}, Blend::none, clip, false));        // off-window target
    CHECK(!scandefer::deferrable(W, H, W, H, full_s, full_d, {}, Blend::blend, clip, true));        // blended
    CHECK(!scandefer::deferrable(W, H, W, H, full_s, full_d, {1, 1, 1, 0.5f}, Blend::none, clip, true));  // alpha mod
    CHECK(!scandefer::deferrable(W, H, W / 2, H, {0, 0, float(W / 2), float(H)}, full_d, {}, Blend::none, clip, true));  // stretched
    CHECK(!scandefer::deferrable(W, H, W, H, full_s, {1, 0, float(W), float(H)}, {}, Blend::none, clip, true));  // offset
    CHECK(!scandefer::deferrable(W, H, W, H, full_s, {0, 4, float(W), float(H - 8)}, {}, Blend::none, clip, true));  // letterbox
    CHECK(!scandefer::deferrable(W, H, W, H, full_s, full_d, {}, Blend::none, Clip{0, 0, W, H - 1}, true));  // clipped
    CHECK(!scandefer::deferrable(W, H, W, H, {0, 0, 32, 18}, full_d, {}, Blend::none, clip, true));  // sub-rect source
    CHECK(!scandefer::enabled_from_env(nullptr) && !scandefer::enabled_from_env("0") && scandefer::enabled_from_env("1"));

    // 1) plain swap: clear, scan copy, present -> direct, no readback, picture = scan
    {
        Model m;
        m.window.resize(W, H);
        m.clear_window();
        m.copy_scan(scan, full_s, full_d, {}, Blend::none);
        CHECK(m.defer.pending() && !m.clear_pending);
        m.present(scan);
        CHECK(m.gpu_presents == 1 && m.readbacks == 0 && !m.defer.pending());
        CHECK(m.presented.px == scan.px);
    }
    // 2) swap with an overlay: pending flushed (one readback) and the picture equals the eager composite
    {
        Model m;
        m.window.resize(W, H);
        m.clear_window();
        m.copy_scan(scan, full_s, full_d, {}, Blend::none);
        m.overlay(scan);
        m.present(scan);
        CHECK(m.gpu_presents == 0 && m.readbacks == 1);
        Image eager;
        eager.resize(W, H);
        clear(eager, {0, 0, 0, 1});
        draw_texture(eager, scan, full_s, full_d, true, {}, Blend::none, full_clip(eager));
        fill_rect(eager, {10, 10, 20, 6}, {1, 0, 0, 1}, Blend::none, full_clip(eager));
        CHECK(m.presented.px == eager.px);
    }
    // 3) non-deferrable copy (letterbox): eager path, nothing pending, the black bars survive
    {
        Model m;
        m.window.resize(W, H);
        m.clear_window();
        m.copy_scan(scan, full_s, {0, 4, float(W), float(H - 8)}, {}, Blend::none);
        CHECK(!m.defer.pending());
        m.present(scan);
        CHECK(m.gpu_presents == 0 && m.presented.at(5, 0)[0] == 0 && m.presented.at(5, 0)[3] == 255);
    }
    // 4) two swaps in a row: second pending replaces nothing stale; counters
    {
        Model m;
        m.window.resize(W, H);
        for (int swap = 0; swap < 3; ++swap) {
            m.clear_window();
            m.copy_scan(scan, full_s, full_d, {}, Blend::none);
            m.present(scan);
        }
        CHECK(m.defer.deferred() == 3 && m.defer.direct_presents() == 3 && m.defer.flushed() == 0);
    }
    // 5) the texture goes away while pending: dropped, nothing to flush or present
    {
        scandefer::Defer d;
        d.set({&scan, full_s, full_d, true, {}, Blend::none});
        d.drop_if(&scan);
        scandefer::Pending p;
        CHECK(!d.pending() && !d.take(p) && d.take_for_present() == nullptr);
    }
    if (g_failures == 0) std::puts("nx_scan_defer_test: all checks passed");
    return g_failures == 0 ? 0 : 1;
}
