// nxsplash: boot splash + stall spinner logic, header-only and host-testable (tests/nx_splash_test.cpp).
// The device side (nx_sdl_render.cpp) feeds frames and a ~15 Hz tick; everything here is pure state + pixels.
//  - image file: the game's own picture captured on this device (never shipped): "NXSP2" + w,h + RGB bytes at
//    half size (640x360), shown upscaled to 1280x720;
//  - capture pick: NWIIU_SPLASH_SWAP=N exact swap, else the first non-black frame after NWIIU_SPLASH_AFTER swaps;
//  - show: splash until the game presents its first non-black frame, then a 200 ms cross-fade;
//  - stall: no present for >= 1 s keeps the last frame and animates a corner spinner (host thread); the first frame
//    after a stall that is black keeps the held frame for up to 4 s (black-hold) so the controller screen does not
//    flash black. Spinner/splash frames are "synthetic": never returned by the rig frame dumps.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdlib>
#include <vector>

namespace nwii::nx::splash {

constexpr uint32_t kW = 1280, kH = 720, kStoreW = 640, kStoreH = 360;
constexpr uint64_t kFadeMs = 200, kStallMs = 1000, kBlackHoldMs = 4000, kSpinStepMs = 80;

// ---- black detection: 64x36 sample grid, a sample is "lit" when any channel > 12; black = <= 1 % lit ----
inline bool is_black(const uint8_t* rgba, uint32_t w, uint32_t h) {
    if (rgba == nullptr || w == 0 || h == 0) return true;
    uint32_t lit = 0, total = 0;
    for (uint32_t gy = 0; gy < 36; ++gy)
        for (uint32_t gx = 0; gx < 64; ++gx, ++total) {
            const uint8_t* p = rgba + (size_t{(gy * h + h / 2) / 36} * w + (gx * w + w / 2) / 64) * 4;
            if (p[0] > 12 || p[1] > 12 || p[2] > 12) ++lit;
        }
    return lit * 100 <= total;  // <= 1 %
}

// ---- file format ----
inline std::vector<uint8_t> encode(const uint8_t* rgba1280x720) {
    std::vector<uint8_t> out;
    const char head[] = "NXSP2";  // 2: guest frames only (NXSP1 files could hold the runtime boot card)
    out.insert(out.end(), head, head + 6);
    const uint32_t wh[2] = {kStoreW, kStoreH};
    out.insert(out.end(), reinterpret_cast<const uint8_t*>(wh), reinterpret_cast<const uint8_t*>(wh) + 8);
    out.reserve(out.size() + size_t{kStoreW} * kStoreH * 3);
    for (uint32_t y = 0; y < kStoreH; ++y)
        for (uint32_t x = 0; x < kStoreW; ++x) {
            uint32_t s[3] = {0, 0, 0};
            for (uint32_t dy = 0; dy < 2; ++dy)
                for (uint32_t dx = 0; dx < 2; ++dx) {
                    const uint8_t* p = rgba1280x720 + (size_t{y * 2 + dy} * kW + x * 2 + dx) * 4;
                    s[0] += p[0]; s[1] += p[1]; s[2] += p[2];
                }
            for (uint32_t c = 0; c < 3; ++c) out.push_back(uint8_t((s[c] + 2) / 4));
        }
    return out;
}
// Returns false on a bad header/size. out = 1280x720 RGBA8 (pixel-replicated 2x, alpha 255).
inline bool decode(const uint8_t* data, size_t size, std::vector<uint8_t>& out) {
    if (data == nullptr || size != 6 + 8 + size_t{kStoreW} * kStoreH * 3 || std::memcmp(data, "NXSP2", 6) != 0) return false;
    uint32_t wh[2];
    std::memcpy(wh, data + 6, 8);
    if (wh[0] != kStoreW || wh[1] != kStoreH) return false;
    out.assign(size_t{kW} * kH * 4, 255);
    const uint8_t* src = data + 14;
    for (uint32_t y = 0; y < kH; ++y)
        for (uint32_t x = 0; x < kW; ++x) {
            const uint8_t* p = src + (size_t{y / 2} * kStoreW + x / 2) * 3;
            uint8_t* d = &out[(size_t{y} * kW + x) * 4];
            d[0] = p[0]; d[1] = p[1]; d[2] = p[2];
        }
    return true;
}
inline bool save_file(const char* path, const uint8_t* rgba1280x720) {
    const std::vector<uint8_t> b = encode(rgba1280x720);
    std::FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const bool ok = std::fwrite(b.data(), 1, b.size(), f) == b.size();
    return std::fclose(f) == 0 && ok;
}
inline bool load_file(const char* path, std::vector<uint8_t>& out) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::vector<uint8_t> b(6 + 8 + size_t{kStoreW} * kStoreH * 3 + 1);
    const size_t n = std::fread(b.data(), 1, b.size(), f);
    std::fclose(f);
    return decode(b.data(), n, out);
}

// ---- which frame becomes the splash ----
struct Pick {
    uint64_t exact_swap{0};  // NWIIU_SPLASH_SWAP (>0 wins)
    uint64_t after{1};       // NWIIU_SPLASH_AFTER
    bool done{false};
    // swap = 1-based present count; returns true once, on the frame to capture.
    bool offer(uint64_t swap, bool non_black) {
        if (done) return false;
        const bool hit = exact_swap > 0 ? swap == exact_swap : (swap > after && non_black);
        if (hit) done = true;
        return hit;
    }
};

// ---- boot splash: hold -> cross-fade -> done ----
enum class Phase { off, hold, fade, done };
struct Show {
    Phase phase{Phase::off};
    uint64_t fade_start{0}, start{0}, max_hold_ms{120000};
    void begin(uint64_t now) { phase = Phase::hold; start = now; }
    bool holding() const { return phase == Phase::hold; }
    // A game frame arrived. Returns the splash alpha (0..255) to lay over it: 255 = show the splash only,
    // 0 = the game frame alone.
    int on_game_frame(uint64_t now, bool non_black) {
        switch (phase) {
        case Phase::off: case Phase::done: return 0;
        case Phase::hold:
            if (non_black || now - start >= max_hold_ms) { phase = Phase::fade; fade_start = now; return 255; }
            return 255;
        case Phase::fade: {
            const uint64_t e = now - fade_start;
            if (e >= kFadeMs) { phase = Phase::done; return 0; }
            return int(255 - e * 255 / kFadeMs);
        }
        }
        return 0;
    }
};

// ---- no-present stall -> spinner; black-hold after it ----
enum class Act { pass, hold_last };
// best6b: the stall spinner ticks in every boost state; its tick never waits on game GPU work (spinner_tick.h).

struct Stall {
    uint64_t last_present{0}, stall_start{0}, hold_until{0};
    bool stalled{false}, hold_black{false}, began{false};
    void reset(uint64_t now) { last_present = now; stalled = false; hold_black = false; }
    // Host thread tick. Returns true when a spinner frame should be drawn now (stalled, or `splash_holding`).
    bool tick(uint64_t now, bool splash_holding) {
        if (!stalled && now - last_present >= kStallMs) { stalled = true; stall_start = now; began = true; }
        return stalled || splash_holding || hold_black;
    }
    // True once, at the start of a stall (the host thread then captures the held frame).
    bool take_began() { const bool b = began; began = false; return b; }
    uint32_t spin_frame(uint64_t now) const { return uint32_t(now / kSpinStepMs); }
    // A game frame was presented.
    Act on_present(uint64_t now, bool black) {
        const bool was_stalled = stalled;
        last_present = now;
        stalled = false;
        if (was_stalled && black) { hold_black = true; hold_until = now + kBlackHoldMs; return Act::hold_last; }
        if (hold_black) {
            if (!black || now >= hold_until) { hold_black = false; return Act::pass; }
            return Act::hold_last;
        }
        return Act::pass;
    }
};

// ---- guest-frame gate (best5) ----
// The runtime's own cards (shader prewarm / boot card) are SDL presents too: they must neither end the splash hold
// nor be captured as the splash. Only a frame after the guest's first GX2 swap counts.
// The runtime also lays its load card over early guest frames (load_block.h card_in_frame_flag): not a game frame.
inline bool game_frame(uint64_t guest_swaps, bool non_black, bool card = false) {
    return guest_swaps > 0 && non_black && !card;
}

// ---- runtime card owns the screen (nxcard) ----
// The shader compile card and the boot loading card are presented by the runtime itself (SDL presents that are not game
// frames). Each stamps loadblock::runtime_card_ms() (steady_clock ms); a plain game picture clears it to 0. While the last
// stamp is younger than kCardOwnMs the splash layer steps aside: the present passes through (no splash picture over the
// card, which hid it for the whole boot prewarm) and the host thread draws no splash/spinner frame over it. A card that
// stops being presented (a long blocking load) hands the screen back after kCardOwnMs.
constexpr uint64_t kCardOwnMs = 1500;
inline bool card_owns_screen(uint64_t card_stamp_ms, uint64_t now_ms) {
    return card_stamp_ms != 0 && now_ms >= card_stamp_ms && now_ms - card_stamp_ms < kCardOwnMs;
}

// ---- start gate (sp_init in nx_sdl_render.cpp) ----
// NWIIU_SPLASH=1, not a scripted rig run (scripted_run: EXIT_SWAP>0 / PAD_SCRIPT / NX_FAKE_HID; BENCH alone is passive),
// and only once per process: SDL_CreateRenderer runs again for a second window (the GamePad popup), and a second start
// would assign over the running tick std::thread (std::terminate).
inline bool should_start(bool already_started, const char* splash, bool scripted) {
    if (already_started) return false;
    if (splash == nullptr || std::strcmp(splash, "1") != 0) return false;
    return !scripted;
}

// ---- spinner: 12 spokes in the bottom-right corner, one bright head with a fading tail ----
inline void draw_spinner(uint8_t* rgba, uint32_t w, uint32_t h, uint32_t frame) {
    const int cx = int(w) - 56, cy = int(h) - 56;
    static const int kDx[12] = {0, 10, 17, 20, 17, 10, 0, -10, -17, -20, -17, -10};
    static const int kDy[12] = {-20, -17, -10, 0, 10, 17, 20, 17, 10, 0, -10, -17};
    for (int i = 0; i < 12; ++i) {
        const int age = int((frame + 12u - uint32_t(i)) % 12u);  // 0 = head
        const int v = 255 - age * 18;
        for (int y = -3; y <= 3; ++y)
            for (int x = -3; x <= 3; ++x) {
                const int px = cx + kDx[i] + x, py = cy + kDy[i] + y;
                if (px < 0 || py < 0 || px >= int(w) || py >= int(h)) continue;
                uint8_t* p = rgba + (size_t(py) * w + size_t(px)) * 4;
                for (int c = 0; c < 3; ++c) p[c] = uint8_t((p[c] * (255 - v / 2) + 255 * (v / 2)) / 255);
            }
    }
}

// dst = splash*alpha + game*(255-alpha); alpha 0..255 (both w x h RGBA8)
inline void blend(uint8_t* dst, const uint8_t* game, const uint8_t* splash, size_t px, int alpha) {
    for (size_t i = 0; i < px * 4; ++i) dst[i] = uint8_t((splash[i] * alpha + game[i] * (255 - alpha)) / 255);
}

// Scripted rig runs never see the splash (their frame dumps stay bit-identical): NWIIU_EXIT_SWAP>0, a pad script, or
// the fake-HID flow. NWIIU_BENCH alone is passive logging (HW play envs keep it) and does NOT block the splash.
template <class Get>
inline bool scripted_run(Get get) {
    const char* e = get("NWIIU_EXIT_SWAP");
    if (e && std::strtoll(e, nullptr, 10) > 0) return true;
    const char* p = get("NWIIU_PAD_SCRIPT");
    if (p && *p) return true;
    const char* f = get("NWIIU_NX_FAKE_HID");
    return f && *f;
}

}  // namespace nwii::nx::splash
