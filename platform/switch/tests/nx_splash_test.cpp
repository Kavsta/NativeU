// nxsplash: splash file roundtrip, capture pick, black detection, cross-fade timing, stall -> spinner -> first
// present state machine, spinner confinement. Synthetic pictures only.
#undef NDEBUG
#include "nx/splash.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

using namespace nwii::nx::splash;
static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

static std::vector<uint8_t> solid(uint8_t r, uint8_t g, uint8_t b) {
    std::vector<uint8_t> v(size_t{kW} * kH * 4);
    for (size_t i = 0; i < v.size(); i += 4) { v[i] = r; v[i + 1] = g; v[i + 2] = b; v[i + 3] = 255; }
    return v;
}
static std::vector<uint8_t> gradient() {
    std::vector<uint8_t> v(size_t{kW} * kH * 4);
    for (uint32_t y = 0; y < kH; ++y)
        for (uint32_t x = 0; x < kW; ++x) {
            uint8_t* p = &v[(size_t{y} * kW + x) * 4];
            p[0] = uint8_t(x / 5); p[1] = uint8_t(y / 3); p[2] = uint8_t((x / 2 + y / 2) & 255); p[3] = 255;
        }
    return v;
}

static void test_scripted_guard() {
    std::map<std::string, std::string> env;
    auto get = [&](const char* k) -> const char* { auto it = env.find(k); return it == env.end() ? nullptr : it->second.c_str(); };
    CHECK(!scripted_run(get));
    env["NWIIU_BENCH"] = "BPEA";             // HW play env: passive bench logging keeps the splash
    CHECK(!scripted_run(get));
    env["NWIIU_EXIT_SWAP"] = "0";
    CHECK(!scripted_run(get));
    env["NWIIU_EXIT_SWAP"] = "4600";
    CHECK(scripted_run(get));
    env.erase("NWIIU_EXIT_SWAP"); env["NWIIU_PAD_SCRIPT"] = "x.txt";
    CHECK(scripted_run(get));
    env.erase("NWIIU_PAD_SCRIPT"); env["NWIIU_NX_FAKE_HID"] = "swap:A:200:60:4";
    CHECK(scripted_run(get));
    env["NWIIU_NX_FAKE_HID"] = "";
    CHECK(!scripted_run(get));
}

int main() {
    test_scripted_guard();
    // best5: runtime cards before the first guest swap are not game frames
    CHECK(!game_frame(0, true));
    CHECK(!game_frame(3, false));
    CHECK(game_frame(1, true));
    CHECK(!game_frame(5, true, true));
    // black detection
    CHECK(is_black(solid(0, 0, 0).data(), kW, kH));
    CHECK(is_black(solid(8, 8, 8).data(), kW, kH));
    CHECK(!is_black(solid(40, 0, 0).data(), kW, kH));
    CHECK(!is_black(gradient().data(), kW, kH));
    CHECK(is_black(nullptr, 0, 0));
    {   // a faint logo (a few lit samples < 1 %) still counts as black; a big one does not
        auto v = solid(0, 0, 0);
        for (uint32_t y = 350; y < 360; ++y) for (uint32_t x = 635; x < 645; ++x) v[(size_t{y} * kW + x) * 4] = 255;
        CHECK(is_black(v.data(), kW, kH));
        for (uint32_t y = 300; y < 420; ++y) for (uint32_t x = 560; x < 720; ++x) v[(size_t{y} * kW + x) * 4] = 255;
        CHECK(!is_black(v.data(), kW, kH));
    }
    // file roundtrip: a smooth picture comes back within 2x2-box error, wrong sizes are refused
    {
        const auto g = gradient();
        const auto enc = encode(g.data());
        CHECK(enc.size() == 14 + size_t{kStoreW} * kStoreH * 3);
        std::vector<uint8_t> back;
        CHECK(decode(enc.data(), enc.size(), back));
        CHECK(back.size() == g.size());
        int worst = 0;
        for (size_t i = 0; i < g.size(); i += 4 * 97)
            for (int c = 0; c < 3; ++c) worst = std::max(worst, std::abs(int(back[i + c]) - int(g[i + c])));
        CHECK(worst <= 12);
        CHECK(back[3] == 255);
        auto bad = enc; bad[0] = 'X';
        CHECK(!decode(bad.data(), bad.size(), back));
        CHECK(!decode(enc.data(), enc.size() - 1, back));
        {   // best5: an NXSP1 file (could hold the runtime boot card) is refused -> recaptured from a guest frame
            auto old = enc; old[4] = '1';
            CHECK(!decode(old.data(), old.size(), back));
        }
        const std::string path = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") + "/nxsplash_test.img";
        CHECK(save_file(path.c_str(), g.data()));
        std::vector<uint8_t> loaded;
        CHECK(load_file(path.c_str(), loaded) && loaded == back);
        std::remove(path.c_str());
        CHECK(!load_file(path.c_str(), loaded));  // missing
        const auto flat = solid(77, 120, 200);  // flat colour is exact
        auto e2 = encode(flat.data());
        CHECK(decode(e2.data(), e2.size(), back) && back[0] == 77 && back[1] == 120 && back[2] == 200);
    }
    // capture pick
    {
        Pick p; p.after = 3;
        CHECK(!p.offer(1, true) && !p.offer(3, true) && !p.offer(4, false));
        CHECK(p.offer(5, true));
        CHECK(!p.offer(6, true));  // once
        Pick e; e.exact_swap = 7;
        CHECK(!e.offer(6, true) && e.offer(7, false) && !e.offer(8, true));
    }
    // cross-fade timing
    {
        Show s;
        CHECK(s.on_game_frame(0, true) == 0);  // off
        s.begin(1000);
        CHECK(s.holding());
        CHECK(s.on_game_frame(1500, false) == 255 && s.holding());
        CHECK(s.on_game_frame(2000, true) == 255 && s.phase == Phase::fade);  // first lit frame: splash still full
        CHECK(s.on_game_frame(2000 + kFadeMs / 2, true) == 255 - int(kFadeMs / 2 * 255 / kFadeMs));
        const int a1 = s.on_game_frame(2050, true), a2 = s.on_game_frame(2150, true);
        CHECK(a1 > a2 && a2 > 0);
        CHECK(s.on_game_frame(2000 + kFadeMs, true) == 0 && s.phase == Phase::done);
        CHECK(s.on_game_frame(9999, false) == 0);
        Show f; f.begin(0); f.max_hold_ms = 5000;  // never lit: the splash gives up
        CHECK(f.on_game_frame(4999, false) == 255 && f.holding());
        CHECK(f.on_game_frame(5000, false) == 255 && f.phase == Phase::fade);
        CHECK(f.on_game_frame(5000 + kFadeMs, false) == 0 && f.phase == Phase::done);
    }
    // stall -> spinner on -> first new present -> spinner off
    {
        Stall st; st.reset(0);
        CHECK(!st.tick(500, false) && !st.stalled);
        CHECK(!st.tick(kStallMs - 1, false));
        CHECK(st.tick(kStallMs, false) && st.stalled && st.take_began() && !st.take_began());
        CHECK(st.tick(5000, false) && st.stalled && !st.take_began());  // stays on, no second begin
        CHECK(st.spin_frame(5000) != st.spin_frame(5000 + kSpinStepMs));
        CHECK(st.on_present(5100, false) == Act::pass && !st.stalled);
        CHECK(!st.tick(5200, false));  // spinner off
        // black first frame after a stall is held, then released by a lit frame
        Stall b; b.reset(0);
        b.tick(2000, false);
        CHECK(b.on_present(2100, true) == Act::hold_last && b.hold_black);
        CHECK(b.tick(2200, false));  // spinner keeps going during the hold
        CHECK(b.on_present(2300, true) == Act::hold_last);
        CHECK(b.on_present(2400, false) == Act::pass && !b.hold_black);
        // the hold times out
        Stall t; t.reset(0);
        t.tick(2000, false);
        CHECK(t.on_present(2000, true) == Act::hold_last);
        CHECK(t.on_present(2000 + kBlackHoldMs, true) == Act::pass && !t.hold_black);
        // a black frame with no stall is passed (genuine fade-to-black stays)
        Stall n; n.reset(0);
        CHECK(n.on_present(100, true) == Act::pass && !n.hold_black);
        // the boot splash spins with no stall at all
        Stall s2; s2.reset(0);
        CHECK(s2.tick(100, true));
    }
    // spinner stays inside its corner box and changes pixels
    {
        auto v = solid(10, 20, 30);
        const auto before = v;
        draw_spinner(v.data(), kW, kH, 3);
        size_t changed = 0;
        for (uint32_t y = 0; y < kH; ++y)
            for (uint32_t x = 0; x < kW; ++x) {
                const size_t i = (size_t{y} * kW + x) * 4;
                if (std::memcmp(&v[i], &before[i], 4) != 0) {
                    ++changed;
                    CHECK(x >= kW - 56 - 24 && x < kW - 56 + 24 && y >= kH - 56 - 24 && y < kH - 56 + 24);
                }
            }
        CHECK(changed > 100);
        auto v2 = before; draw_spinner(v2.data(), kW, kH, 4);
        CHECK(v2 != v);  // animates
    }
    // blend endpoints
    {
        auto a = solid(0, 0, 0), b = solid(200, 100, 50), o = a;
        blend(o.data(), a.data(), b.data(), size_t{kW} * kH, 255);
        CHECK(o[0] == 200 && o[1] == 100);
        blend(o.data(), a.data(), b.data(), size_t{kW} * kH, 0);
        CHECK(o[0] == 0);
        blend(o.data(), a.data(), b.data(), size_t{kW} * kH, 128);
        CHECK(o[0] > 90 && o[0] < 110);
    }
    // nxreview: start gate - word, rig captures, once per process (second renderer = no second tick thread)
    {
        CHECK(should_start(false, "1", false));
        CHECK(!should_start(true, "1", false));  // already started (popup renderer)
        CHECK(!should_start(false, nullptr, false));
        CHECK(!should_start(false, "0", false));
        CHECK(!should_start(false, "1", true));  // scripted rig run
    }
    // nxcard: a runtime card presented within kCardOwnMs owns the screen; stale / cleared / never = splash rules
    {
        CHECK(!card_owns_screen(0, 5000));                 // never presented / cleared by a game picture
        CHECK(card_owns_screen(5000, 5000));               // same ms
        CHECK(card_owns_screen(5000, 5000 + kCardOwnMs - 1));
        CHECK(!card_owns_screen(5000, 5000 + kCardOwnMs)); // card stopped: splash/spinner back
        CHECK(!card_owns_screen(6000, 5000));              // stamp from the future (clock skew): not owned
        // boot: splash holds, card frames keep the splash from replacing them, hold itself is untouched
        Show s; s.begin(1000);
        CHECK(s.holding());
        CHECK(card_owns_screen(1200, 1300) && s.holding());
    }
    if (g_failures) { std::fprintf(stderr, "%d failures\n", g_failures); return 1; }
    std::puts("nx_splash_test ok");
    return 0;
}
