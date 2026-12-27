#pragma once

// pmload NWIIU_LOAD_OVERLAY=1: decides when the presented frame is not a valid
// game picture (the game is loading / streaming, shaders are still compiling)
// so the window shows a clean loading card instead of whatever the renderer
// managed to draw. No SDL, no GPU: unit tested in tests/load_overlay_test.cpp.
// The drawing lives in compile_card.h (draw_loading).
//
// Evidence per swap (all cheap counters the renderer already has):
//   fallback draws  GPU path gave up on a draw and the 2D software fallback ran
//                   (full-screen glyph atlas / GamePad icon garbage, the
//                   collaborator screenshot); default: 1 draw is enough
//   skipped draws   draws dropped because their pipeline/translation is still
//                   being built (NWIIU_SHADER_ASYNC); default: 1 draw
//   no TV scan-out  the swap did not copy a colour buffer to the TV scan
//                   target (nothing valid to show); default: 3 swaps in a row
//   unpatched DL    the game bound PM4 display-list shaders while
//                   NWIIU_DL_PATCH_SHADERS is unset (Color Splash: every UI draw
//                   then runs a bogus shader = glyph atlas / GamePad icon over
//                   the whole window); counted by gx2_runtime; default: 1 bind
//   stall           the gap since the previous swap exceeded stall_ms
//                   (blocking load / compile); the frame after a stall is
//                   covered for hold_ms
// Enter on the first qualifying swap, leave after min_show_ms and exit_good
// clean swaps; the card then fades out over fade_ms (alpha 1 -> 0), so the
// hand-back to the game frame is a short cross-fade, not a pop.
//
//   NWIIU_LOAD_OVERLAY=1             on (default off)
//   NWIIU_LOAD_OVERLAY_FALLBACK=N    fallback draws per swap that count as bad (0 = ignore)
//   NWIIU_LOAD_OVERLAY_SKIPPED=N     skipped draws per swap that count as bad (0 = ignore)
//   NWIIU_LOAD_OVERLAY_UNPATCHED=N   unpatched display-list binds per swap (0 = ignore)
//   NWIIU_LOAD_OVERLAY_NOSCAN=N      consecutive swaps without a TV copy (0 = ignore)
//   NWIIU_LOAD_OVERLAY_STALL_MS=N    swap gap that arms the card (0 = ignore)
//   NWIIU_LOAD_OVERLAY_HOLD_MS=N     minimum time the card stays (default 500)
//   NWIIU_LOAD_OVERLAY_GOOD=N        clean swaps needed to leave (default 3)
//   NWIIU_LOAD_OVERLAY_FADE_MS=N     fade-out time (default 200)
//   NWIIU_LOAD_TITLE=text            heading on the card (default LOADING)
//
// nxslow boot gate (NWIIU_BOOT_CARD=N, N >= 1; default off): the card is up from the first swap
// until the first swap that issued at least N GPU draws (the game's first real picture; boot-time
// swaps of a cleared window have 0 draws), then leaves by the usual exit_good / hold / fade rules.
// While the gate is open and no swap arrives for NWIIU_BOOT_CARD_IDLE_MS (default 33; nxcard, was 250 = a 4 fps card) the
// render thread redraws the card on its own (idle_card_due), so the spinner keeps moving through a
// long blocking load with no swaps at all. Without NWIIU_LOAD_OVERLAY the boot gate is the only
// reason (fallback / skipped / unpatched / no-scan / stall are off), so in-game behaviour is unchanged.

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace nwii::runtime::loadscreen {

// Fed by gx2_runtime when a display-list shader bind is skipped because
// NWIIU_DL_PATCH_SHADERS is unset; read per swap by the renderer.
inline std::atomic<uint64_t>& unpatched_binds() {
    static std::atomic<uint64_t> n{0};
    return n;
}

struct Config {
    bool enabled{false};
    uint32_t fallback_draws{1};
    uint32_t skipped_draws{1};
    uint32_t unpatched_binds{1};
    uint32_t no_scan_swaps{3};
    uint64_t stall_ms{1500};
    uint64_t hold_ms{500};
    uint32_t exit_good{3};
    uint64_t fade_ms{200};
    uint32_t boot_draws{0};     // nxslow NWIIU_BOOT_CARD: 0 = no boot gate
    uint64_t boot_idle_ms{33};  // nxslow NWIIU_BOOT_CARD_IDLE_MS (nxcard: 250 -> 33, the spinner/bar move at ~30 Hz)
};

// Strict unsigned parse; garbage / negative / overflow / empty keeps `fallback`.
inline uint64_t parse_count(const char* text, uint64_t fallback) {
    if (text == nullptr || text[0] == '\0' || text[0] == '-' || text[0] == '+' ||
        text[0] == ' ') {
        return fallback;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long long v = std::strtoull(text, &end, 10);
    if (end == text || *end != '\0' || errno == ERANGE) {
        return fallback;
    }
    return v;
}

inline bool parse_flag(const char* text) {
    return text != nullptr && text[0] != '\0' && text[0] != '0';
}

template <class Getenv>
inline Config config_from_env(Getenv&& get) {
    Config c;
    c.enabled = parse_flag(get("NWIIU_LOAD_OVERLAY"));
    c.fallback_draws = static_cast<uint32_t>(std::min<uint64_t>(
        parse_count(get("NWIIU_LOAD_OVERLAY_FALLBACK"), c.fallback_draws), 1u << 30));
    c.skipped_draws = static_cast<uint32_t>(std::min<uint64_t>(
        parse_count(get("NWIIU_LOAD_OVERLAY_SKIPPED"), c.skipped_draws), 1u << 30));
    c.unpatched_binds = static_cast<uint32_t>(std::min<uint64_t>(
        parse_count(get("NWIIU_LOAD_OVERLAY_UNPATCHED"), c.unpatched_binds), 1u << 30));
    c.no_scan_swaps = static_cast<uint32_t>(std::min<uint64_t>(
        parse_count(get("NWIIU_LOAD_OVERLAY_NOSCAN"), c.no_scan_swaps), 1u << 30));
    c.stall_ms = parse_count(get("NWIIU_LOAD_OVERLAY_STALL_MS"), c.stall_ms);
    c.hold_ms = parse_count(get("NWIIU_LOAD_OVERLAY_HOLD_MS"), c.hold_ms);
    c.exit_good = static_cast<uint32_t>(std::max<uint64_t>(
        1, std::min<uint64_t>(
               parse_count(get("NWIIU_LOAD_OVERLAY_GOOD"), c.exit_good), 1u << 30)));
    c.fade_ms = parse_count(get("NWIIU_LOAD_OVERLAY_FADE_MS"), c.fade_ms);
    c.boot_draws = static_cast<uint32_t>(std::min<uint64_t>(parse_count(get("NWIIU_BOOT_CARD"), 0), 1u << 30));
    c.boot_idle_ms = std::max<uint64_t>(16, parse_count(get("NWIIU_BOOT_CARD_IDLE_MS"), c.boot_idle_ms));
    if (c.boot_draws != 0 && !c.enabled) {
        // boot gate alone: no other reason may raise the card
        c.enabled = true;
        c.fallback_draws = c.skipped_draws = c.unpatched_binds = c.no_scan_swaps = 0;
        c.stall_ms = 0;
    }
    return c;
}

enum class Reason : uint8_t { None, Fallback, Skipped, Unpatched, NoScan, Stall, Boot };

inline const char* reason_name(Reason r) {
    switch (r) {
    case Reason::Fallback: return "fallback-draws";
    case Reason::Skipped: return "pending-shaders";
    case Reason::Unpatched: return "dl-shaders-unpatched";
    case Reason::NoScan: return "no-tv-scanout";
    case Reason::Stall: return "stall";
    case Reason::Boot: return "starting";
    default: return "none";
    }
}

// What the renderer reports for one swap.
struct SwapEvidence {
    uint64_t now_ms{};
    uint32_t fallback_draws{};  // GPU draws that ran the 2D software fallback
    uint32_t skipped_draws{};   // draws dropped while a build was pending
    bool tv_scan_copied{true};  // a colour buffer was copied to the TV scan target
    uint32_t unpatched_binds{}; // display-list shader binds skipped (gate unset)
    uint32_t draws{};           // GPU draws issued since the previous swap (boot gate)
};

struct View {
    bool show{false};    // draw the card this swap
    float alpha{0.0f};   // card opacity 0..1 (< 1 while fading out)
    Reason reason{Reason::None};
    uint64_t shown_ms{0};   // time since the card appeared
    uint64_t swaps_hidden{0};  // swaps covered so far in this episode
};

class Detector {
public:
    explicit Detector(Config c = {}) : cfg_(c), boot_open_(c.enabled && c.boot_draws != 0) {}
    // nxslow: the boot gate is still waiting for the first real picture.
    bool boot_open() const { return boot_open_; }
    uint64_t boot_closed_swaps() const { return boot_swaps_; }
    // Render-thread idle redraw while the boot gate is open: no swap/redraw for boot_idle_ms.
    bool idle_card_due(uint64_t now_ms, uint64_t last_present_ms) const {
        return boot_open_ && now_ms >= last_present_ms + cfg_.boot_idle_ms;
    }

    const Config& config() const { return cfg_; }
    uint64_t episodes() const { return episodes_; }
    uint64_t covered_swaps() const { return covered_; }

    View step(const SwapEvidence& e) {
        View v;
        if (!cfg_.enabled) {
            return v;
        }
        Reason bad = Reason::None;
        if (boot_open_) {
            ++boot_swaps_;
            if (e.draws >= cfg_.boot_draws) {
                boot_open_ = false;  // first real picture: leave by the normal exit rules
            } else {
                bad = Reason::Boot;
            }
        }
        if (bad != Reason::None) {
        } else if (cfg_.fallback_draws != 0 && e.fallback_draws >= cfg_.fallback_draws) {
            bad = Reason::Fallback;
        } else if (cfg_.skipped_draws != 0 && e.skipped_draws >= cfg_.skipped_draws) {
            bad = Reason::Skipped;
        } else if (cfg_.unpatched_binds != 0 && e.unpatched_binds >= cfg_.unpatched_binds) {
            bad = Reason::Unpatched;
        }
        no_scan_streak_ = e.tv_scan_copied ? 0 : no_scan_streak_ + 1;
        if (bad == Reason::None && cfg_.no_scan_swaps != 0 &&
            no_scan_streak_ >= cfg_.no_scan_swaps) {
            bad = Reason::NoScan;
        }
        if (bad == Reason::None && cfg_.stall_ms != 0 && last_now_ != 0 &&
            e.now_ms > last_now_ && e.now_ms - last_now_ >= cfg_.stall_ms) {
            bad = Reason::Stall;
        }
        last_now_ = e.now_ms;

        if (bad != Reason::None) {
            good_streak_ = 0;
            reason_ = bad;
            if (!showing_) {
                showing_ = true;
                shown_since_ = e.now_ms;
                swaps_hidden_ = 0;
                ++episodes_;
            }
            fade_start_ = 0;
        } else if (showing_) {
            ++good_streak_;
            if (good_streak_ >= cfg_.exit_good &&
                e.now_ms >= shown_since_ + cfg_.hold_ms) {
                showing_ = false;
                fade_start_ = e.now_ms;
                fade_from_ = shown_since_;
            }
        }
        if (showing_) {
            ++swaps_hidden_;
            ++covered_;
            v.show = true;
            v.alpha = 1.0f;
            v.reason = reason_;
            v.shown_ms = e.now_ms - shown_since_;
            v.swaps_hidden = swaps_hidden_;
            return v;
        }
        if (fade_start_ != 0 && cfg_.fade_ms != 0 &&
            e.now_ms < fade_start_ + cfg_.fade_ms) {
            v.show = true;
            v.alpha = 1.0f - static_cast<float>(e.now_ms - fade_start_) /
                                 static_cast<float>(cfg_.fade_ms);
            v.reason = reason_;
            v.shown_ms = e.now_ms - fade_from_;
            v.swaps_hidden = swaps_hidden_;
            return v;
        }
        fade_start_ = 0;
        return v;
    }

private:
    Config cfg_;
    bool boot_open_{false};
    uint64_t boot_swaps_{0};
    bool showing_{false};
    Reason reason_{Reason::None};
    uint64_t shown_since_{0}, fade_start_{0}, fade_from_{0}, last_now_{0};
    uint64_t swaps_hidden_{0}, episodes_{0}, covered_{0};
    uint32_t good_streak_{0}, no_scan_streak_{0};
};

}  // namespace nwii::runtime::loadscreen
