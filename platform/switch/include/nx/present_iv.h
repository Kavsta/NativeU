#pragma once

// nxswhd49 (2026-12-26, swhd row 8 pacing): the swapchain's own present interval (dkSwapchainSetSwapInterval).
//
//   NWIIU_NX_PRESENT_IV=off|auto|2   default off (the swapchain keeps libnx's interval 1, as before)
//     auto  interval 2 while the game's effective GX2 interval is >= 2 (30 fps: FRAME_PIN_30 / TARGET_FPS / the
//           game's own 30 fps mode, read from dynres::intervals()), 1 otherwise
//     2     interval 2 always (a 60 fps phase then runs at 30 presents/s: measurement only)
//   NWIIU_NX_PRESENT_LATE=1   with interval 2: a present that comes later than two vblanks + NWIIU_NX_PRESENT_LATE_US
//           (default 4000) after the previous one goes out with interval 1 (shown at the next vblank instead of
//           waiting out the 2-vblank minimum); the next on-time present goes back to 2.
//
// Why (SwitchWakerHD row 8): at 30 fps with interval 1 an image that is ready early is shown after one vblank, so
// the screen gets a 16.7 ms frame next to a 50 ms one (judder) even when the average is 30. Interval 2 makes the
// compositor hold every image two vblanks. The FRAME_PIN_30 rows (leaf-bounce fix, game step) are not touched:
// they set the GX2 interval this reads.
//
// Pure logic, no libnx: nx_present.cpp calls decide() before dkQueuePresentImage; nx_present_iv_test drives it with
// synthetic times.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace nwii::nx::presentiv {

enum class Mode : uint8_t { off = 0, automatic, two };

inline Mode parse_mode(const char* v) {
    if (v == nullptr) return Mode::off;
    if (std::strcmp(v, "auto") == 0) return Mode::automatic;
    if (std::strcmp(v, "2") == 0) return Mode::two;
    return Mode::off;
}
inline bool parse_flag(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }
inline int64_t parse_late_us(const char* v) {
    if (v == nullptr || *v == '\0') return 4000;
    char* end = nullptr;
    const long n = std::strtol(v, &end, 10);
    return (end != v && *end == '\0' && n >= 0 && n <= 16000) ? n : 4000;
}

inline constexpr int64_t kVblankNs = 16666667;  // Switch panel / dock: 60 Hz

struct Stats {
    uint64_t presents = 0, iv2 = 0, iv1 = 0, late = 0, changes = 0;
};

class Pacer {
public:
    Pacer(Mode mode, bool late_on, int64_t late_us) : mode_(mode), late_on_(late_on), late_ns_(late_us * 1000) {}
    Mode mode() const { return mode_; }
    bool on() const { return mode_ != Mode::off; }

    // The interval for this present. guest_iv = effective GX2 interval (0 / 1 / 2 / ...), now_ns = monotonic.
    // *changed = the caller must call dkSwapchainSetSwapInterval (first present, or a different value).
    uint32_t decide(uint32_t guest_iv, int64_t now_ns, bool* changed) {
        uint32_t iv = 1;
        if (mode_ == Mode::two || (mode_ == Mode::automatic && guest_iv >= 2)) iv = 2;
        if (iv == 2 && late_on_ && last_ns_ != 0 && now_ns - last_ns_ > 2 * kVblankNs + late_ns_) {
            iv = 1;
            ++stats_.late;
        }
        last_ns_ = now_ns;
        ++stats_.presents;
        if (iv == 2) ++stats_.iv2; else ++stats_.iv1;
        *changed = iv != current_;
        if (*changed) {
            current_ = iv;
            ++stats_.changes;
        }
        return iv;
    }
    const Stats& stats() const { return stats_; }

    // "nxpresentiv: mode=auto late=1 presents=N iv2=N iv1=N late_flips=N changes=N" (cumulative)
    std::string line() const {
        char buf[200];
        std::snprintf(buf, sizeof buf,
                      "nxpresentiv: mode=%s late=%d presents=%llu iv2=%llu iv1=%llu late_flips=%llu changes=%llu",
                      mode_ == Mode::two ? "2" : mode_ == Mode::automatic ? "auto" : "off", late_on_ ? 1 : 0,
                      static_cast<unsigned long long>(stats_.presents), static_cast<unsigned long long>(stats_.iv2),
                      static_cast<unsigned long long>(stats_.iv1), static_cast<unsigned long long>(stats_.late),
                      static_cast<unsigned long long>(stats_.changes));
        return buf;
    }

private:
    Mode mode_;
    bool late_on_;
    int64_t late_ns_;
    int64_t last_ns_ = 0;
    uint32_t current_ = 0;  // 0 = never set (the swapchain has libnx's default 1)
    Stats stats_;
};

}  // namespace nwii::nx::presentiv
