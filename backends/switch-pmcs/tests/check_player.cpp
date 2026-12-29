// Build on the host with -DPMCS_PLAYER=1 against the assembled player sources.
#include "scbl/pad.h"
#include "yexp/title_pmcs/player_controls.h"
#include "yexp/title_pmcs/single_screen.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace pmcsplayer;

static void check_preference() {
    namespace fs = std::filesystem;
    auto path = (fs::temp_directory_path() / "pmcs-player-XXXXXX").string();
    if (!mkdtemp(path.data())) std::abort();
    const fs::path user = fs::path(path) / "user";
    const auto file = user / "cf.bin";
    auto read = [&] {
        std::ifstream stream(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };
    assert(initial_preference(path) == Preference::Created);
    std::string expected(12, '\0');
    expected[4] = 1;
    assert(read() == expected);
    std::ofstream(file, std::ios::binary) << "prior choice";
    assert(initial_preference(path) == Preference::Existing);
    assert(read() == "prior choice");
    fs::remove(file);
    fs::remove(user);
    fs::remove(path);
}

static void check_display() {
    Display d;
    bool pad = true;
    assert(!d.follow(0, 0, pad) && pad);
    assert(d.follow(854, 480, pad) && !pad);
    assert(d.follow(1280, 720, pad) && pad);
    pad = false; // A manual selection must survive the same role.
    assert(!d.follow(1280, 720, pad) && !pad);
    assert(!d.follow(640, 360, pad) && !pad);
    assert(d.follow(854, 480, pad) && !pad);
    assert(d.follow(1280, 720, pad) && pad);
    Toggle t;
    constexpr uint32_t mask = pad::kZL | pad::kZR | pad::kMinus;
    auto step = [&](uint32_t held, uint32_t want, bool change) {
        assert(t.step(held, mask) == change && held == want);
    };
    step(pad::kMinus, pad::kMinus, false);
    step(0, 0, false);
    step(mask, 0, true);
    step(mask | pad::kA, pad::kA, false);
    step(pad::kMinus, 0, false);
    step(mask, 0, false);
    step(0, 0, false);
    step(mask, 0, true);
}

int main() {
    check_preference();
    check_display();
    for (int y = 0; y < 720; ++y) {
        for (int x = 0; x < 1280; ++x) {
            const auto point = contact(true, x / 1280.f, y / 720.f);
            assert(point.down && !point.invalid);
            assert(int((point.x - 92) / 3883.0 * 1280) == x);
            assert(int((4095 - point.y - 254) / 3694.0 * 720) == y);
        }
    }
    assert(!contact(false, .5f, .3f).down);
    for (float v : {-1.f, 1.f, 2.f, NAN, INFINITY}) {
        assert(contact(true, v, 0).invalid == 3);
        assert(contact(true, 0, v).invalid == 3);
    }
    puts("Passed preference, display, chord, invalid contact and 921600 panel pixel checks.");
}
