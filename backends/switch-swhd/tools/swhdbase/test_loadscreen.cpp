// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER. Host unit tests of YEXP_LOADSCREEN's logic (runtime/src/yexp/yexp_loadscreen.h):
// synthetic TGAs and folders only (no game file). Run: tools/swhdbase/test_loadscreen.sh
#include "yexp_loadscreen.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <string>
#include <vector>

using namespace yexp_loadscreen;

static int g_fail = 0, g_checks = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        ++g_checks;                                                      \
        if (!(c)) {                                                      \
            ++g_fail;                                                    \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        }                                                                \
    } while (0)

// an 18-byte TGA header
static std::vector<uint8_t> header(uint8_t type, uint16_t w, uint16_t h, uint8_t bpp, uint8_t desc, uint8_t idlen = 0,
                                   uint8_t cmtype = 0, uint16_t cmfirst = 0, uint16_t cmlen = 0, uint8_t cmbits = 0) {
    return {idlen, cmtype, type, uint8_t(cmfirst), uint8_t(cmfirst >> 8), uint8_t(cmlen), uint8_t(cmlen >> 8), cmbits,
            0, 0, 0, 0, uint8_t(w), uint8_t(w >> 8), uint8_t(h), uint8_t(h >> 8), bpp, desc};
}
static void add(std::vector<uint8_t>& v, std::initializer_list<int> b) {
    for (int x : b) v.push_back(uint8_t(x));
}
// decoded from a heap copy of exactly n bytes (the sanitizer sees any read past the end)
static bool decode_exact(const std::vector<uint8_t>& v, size_t n, Image& im) {
    uint8_t* b = new uint8_t[n ? n : 1];
    memcpy(b, v.data(), std::min(n, v.size()));
    const bool ok = decode_tga(b, n, im);
    delete[] b;
    return ok;
}
static bool px(const Image& im, uint32_t x, uint32_t y, int r, int g, int b) {
    const uint8_t* p = &im.rgba[(size_t(y) * im.w + x) * 4];
    return p[0] == r && p[1] == g && p[2] == b && p[3] == 255;
}

static void test_word() {
    CHECK(enabled(nullptr));
    CHECK(enabled(""));
    CHECK(!enabled("0"));
    CHECK(enabled("1"));
    CHECK(enabled("2"));
    CHECK(enabled("00"));
    CHECK(enabled("01"));
}

static void test_tga_true_colour() {
    // 24-bit, bottom-left origin, 2x2: file rows bottom first, pixels BGR
    std::vector<uint8_t> t = header(2, 2, 2, 24, 0);
    add(t, {1, 2, 3, 4, 5, 6});      // bottom row: (3,2,1) (6,5,4)
    add(t, {7, 8, 9, 10, 11, 12});   // top row: (9,8,7) (12,11,10)
    Image im;
    CHECK(decode_tga(t.data(), t.size(), im));
    CHECK(im.valid() && im.w == 2 && im.h == 2);
    CHECK(px(im, 0, 0, 9, 8, 7) && px(im, 1, 0, 12, 11, 10));
    CHECK(px(im, 0, 1, 3, 2, 1) && px(im, 1, 1, 6, 5, 4));
    // 32-bit, top-left origin, alpha forced opaque
    t = header(2, 2, 1, 32, 0x28);
    add(t, {10, 20, 30, 0, 40, 50, 60, 7});
    CHECK(decode_tga(t.data(), t.size(), im));
    CHECK(px(im, 0, 0, 30, 20, 10) && px(im, 1, 0, 60, 50, 40));
    // right-to-left (bit 4), top origin
    t = header(2, 2, 1, 24, 0x30);
    add(t, {1, 1, 1, 2, 2, 2});
    CHECK(decode_tga(t.data(), t.size(), im));
    CHECK(px(im, 0, 0, 2, 2, 2) && px(im, 1, 0, 1, 1, 1));
    // 16-bit (A1R5G5B5): red 31, green 0, blue 31 -> 255 0 255; then pure green 31 -> 0 255 0
    t = header(2, 2, 1, 16, 0x20);
    const uint16_t a = (31 << 10) | 31, b = 31 << 5;
    add(t, {a & 255, a >> 8, b & 255, b >> 8});
    CHECK(decode_tga(t.data(), t.size(), im));
    CHECK(px(im, 0, 0, 255, 0, 255) && px(im, 1, 0, 0, 255, 0));
    // 15-bit is read like 16
    t = header(2, 1, 1, 15, 0x20);
    add(t, {a & 255, a >> 8});
    CHECK(decode_tga(t.data(), t.size(), im) && px(im, 0, 0, 255, 0, 255));
    // an image id is skipped
    t = header(2, 1, 1, 24, 0x20, 3);
    add(t, {99, 99, 99, 5, 6, 7});
    CHECK(decode_tga(t.data(), t.size(), im) && px(im, 0, 0, 7, 6, 5));
}

static void test_tga_grey_and_mapped() {
    std::vector<uint8_t> t = header(3, 2, 1, 8, 0x20);
    add(t, {0, 200});
    Image im;
    CHECK(decode_tga(t.data(), t.size(), im) && px(im, 0, 0, 0, 0, 0) && px(im, 1, 0, 200, 200, 200));
    // colour-mapped, 24-bit palette of 2 starting at 1 (index 0 unset = black)
    t = header(1, 3, 1, 8, 0x20, 0, 1, 1, 2, 24);
    add(t, {3, 2, 1, 6, 5, 4});  // palette 1 = (1,2,3), 2 = (4,5,6)
    add(t, {1, 2, 0});
    CHECK(decode_tga(t.data(), t.size(), im));
    CHECK(px(im, 0, 0, 1, 2, 3) && px(im, 1, 0, 4, 5, 6) && px(im, 2, 0, 0, 0, 0));
    // 16-bit palette
    t = header(1, 1, 1, 8, 0x20, 0, 1, 0, 1, 16);
    const uint16_t c = 31 << 10;
    add(t, {c & 255, c >> 8, 0});
    CHECK(decode_tga(t.data(), t.size(), im) && px(im, 0, 0, 255, 0, 0));
    // 32-bit palette entries (4 bytes each)
    t = header(1, 2, 1, 8, 0x20, 0, 1, 0, 2, 32);
    add(t, {1, 2, 3, 0, 4, 5, 6, 0, 1, 0});
    CHECK(decode_tga(t.data(), t.size(), im) && px(im, 0, 0, 6, 5, 4) && px(im, 1, 0, 3, 2, 1));
    // an index past the palette
    t = header(1, 1, 1, 8, 0x20, 0, 1, 0, 1, 24);
    add(t, {1, 2, 3, 1});
    CHECK(!decode_tga(t.data(), t.size(), im) && !im.valid());
    // type 1 without a palette
    t = header(1, 1, 1, 8, 0x20);
    add(t, {0});
    CHECK(!decode_tga(t.data(), t.size(), im));
    // a palette of a bad entry size
    t = header(1, 1, 1, 8, 0x20, 0, 1, 0, 1, 8);
    add(t, {1, 0});
    CHECK(!decode_tga(t.data(), t.size(), im));
    // a palette cut short
    t = header(1, 1, 1, 8, 0x20, 0, 1, 0, 2, 24);
    add(t, {1, 2, 3});
    CHECK(!decode_exact(t, t.size(), im));
}

static void test_tga_rle() {
    // RLE 24-bit, top origin, 4x1: a run of 3 then a raw packet of 1
    std::vector<uint8_t> t = header(10, 4, 1, 24, 0x20);
    add(t, {0x82, 1, 2, 3, 0x00, 4, 5, 6});
    Image im;
    CHECK(decode_tga(t.data(), t.size(), im));
    CHECK(px(im, 0, 0, 3, 2, 1) && px(im, 2, 0, 3, 2, 1) && px(im, 3, 0, 6, 5, 4));
    // a run over the end of the image
    t = header(10, 2, 1, 24, 0x20);
    add(t, {0x82, 1, 2, 3});
    CHECK(!decode_tga(t.data(), t.size(), im));
    // a raw packet cut short
    t = header(10, 2, 1, 24, 0x20);
    add(t, {0x01, 1, 2, 3});
    CHECK(!decode_tga(t.data(), t.size(), im));
    // a run packet without its pixel
    t = header(10, 2, 1, 24, 0x20);
    add(t, {0x81, 1, 2});
    CHECK(!decode_tga(t.data(), t.size(), im));
    // packets end before the image does
    t = header(10, 3, 1, 24, 0x20);
    add(t, {0x81, 1, 2, 3});
    CHECK(!decode_exact(t, t.size(), im));
    // RLE grey (11) and RLE mapped (9)
    t = header(11, 3, 1, 8, 0x20);
    add(t, {0x82, 77});
    CHECK(decode_tga(t.data(), t.size(), im) && px(im, 2, 0, 77, 77, 77));
    t = header(9, 2, 1, 8, 0x20, 0, 1, 0, 1, 24);
    add(t, {9, 8, 7, 0x81, 0});
    CHECK(decode_tga(t.data(), t.size(), im) && px(im, 1, 0, 7, 8, 9));
}

static void test_tga_bad() {
    Image im;
    CHECK(!decode_tga(nullptr, 100, im));
    std::vector<uint8_t> t = header(2, 1, 1, 24, 0);
    CHECK(!decode_exact(t, 17, im));             // header cut short
    CHECK(!decode_tga(t.data(), t.size(), im));  // no pixels
    add(t, {1, 2});
    CHECK(!decode_tga(t.data(), t.size(), im));  // one byte short
    add(t, {3});
    CHECK(decode_tga(t.data(), t.size(), im));   // exactly enough
    std::vector<uint8_t> z = header(0, 1, 1, 8, 0);  // type 0 (no image) at a depth grey would take
    add(z, {1, 2, 3});
    CHECK(!decode_exact(z, z.size(), im));
    for (uint8_t type : {0, 4, 8, 12, 32}) {
        std::vector<uint8_t> u = header(type, 1, 1, 24, 0);
        add(u, {1, 2, 3});
        CHECK(!decode_tga(u.data(), u.size(), im));
    }
    std::vector<uint8_t> u = header(2, 0, 1, 24, 0);
    CHECK(!decode_tga(u.data(), u.size(), im));  // width 0
    u = header(2, 1, 0, 24, 0);
    CHECK(!decode_tga(u.data(), u.size(), im));  // height 0
    u = header(2, 4097, 1, 24, 0);
    u.resize(u.size() + 4097 * 3);
    CHECK(!decode_tga(u.data(), u.size(), im));  // over 4096
    u = header(2, 4096, 1, 24, 0);
    u.resize(u.size() + 4096 * 3);
    CHECK(decode_tga(u.data(), u.size(), im) && im.w == 4096);  // 4096 itself is fine
    u = header(2, 1, 4097, 24, 0);
    u.resize(u.size() + 4097 * 3);
    CHECK(!decode_tga(u.data(), u.size(), im));
    for (uint8_t bpp : {8, 12, 31, 48}) {  // true colour at a depth it has not
        std::vector<uint8_t> v = header(2, 1, 1, bpp, 0);
        v.resize(v.size() + 8);
        CHECK(!decode_tga(v.data(), v.size(), im));
    }
    std::vector<uint8_t> v = header(3, 1, 1, 16, 0);  // grey is 8-bit only
    v.resize(v.size() + 2);
    CHECK(!decode_tga(v.data(), v.size(), im));
    v = header(1, 1, 1, 16, 0, 0, 1, 0, 1, 24);  // mapped is 8-bit only
    v.resize(v.size() + 5);
    CHECK(!decode_tga(v.data(), v.size(), im));
}

static bool rect(const Rect& r, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    return r.x == x && r.y == y && r.w == w && r.h == h;
}

static void test_fit() {
    CHECK(rect(fit(1280, 720, 1280, 720), 0, 0, 1280, 720));
    CHECK(rect(fit(1280, 720, 1920, 1080), 0, 0, 1920, 1080));
    CHECK(rect(fit(1280, 720, 1280, 800), 0, 40, 1280, 720));   // bars above and below
    CHECK(rect(fit(640, 480, 1280, 720), 160, 0, 960, 720));    // 4:3: bars left and right
    CHECK(rect(fit(1280, 720, 640, 360), 0, 0, 640, 360));      // smaller window
    CHECK(rect(fit(0, 720, 1280, 720), 0, 0, 1280, 720));       // no picture: the window
    CHECK(rect(fit(1280, 0, 1280, 720), 0, 0, 1280, 720));
    CHECK(rect(fit(1, 4096, 1280, 720), 639, 0, 1, 720));       // a sliver keeps 1 pixel
    CHECK(rect(fit(4096, 1, 1280, 720), 0, 359, 1280, 1));
}

static void test_bar() {
    CHECK(rect(bar_track(1280, 720, false), 240, 344, 800, 32));  // the old place
    CHECK(rect(bar_track(1280, 720, true), 240, 664, 800, 8));
    CHECK(rect(bar_track(1920, 1080, false), 360, 516, 1200, 48));
    CHECK(rect(bar_track(1920, 1080, true), 360, 996, 1200, 12));
    const Rect t = bar_track(1280, 720, true);
    CHECK(rect(bar_fill(t, 0, 100), 240, 664, 0, 8));
    CHECK(rect(bar_fill(t, 50, 100), 240, 664, 400, 8));
    CHECK(rect(bar_fill(t, 100, 100), 240, 664, 800, 8));
    CHECK(rect(bar_fill(t, 250, 100), 240, 664, 800, 8));  // never wider than the track
    CHECK(rect(bar_fill(t, 1, 0), 240, 664, 800, 8));      // total 0 counts as 1
    CHECK(rect(bar_fill(t, 0, 0), 240, 664, 0, 8));
    // the old code's integer steps: 800 * done / total
    CHECK(bar_fill(t, 1, 3).w == 266 && bar_fill(t, 2, 3).w == 533);
    CHECK(bar_fill(t, 1ull << 62, 100).w == 800);  // a huge count does not wrap to an empty bar
    // a huge total does not overflow
    CHECK(bar_fill(t, (1ull << 40), (1ull << 41)).w == 400);
}

static std::string g_tmp;
static void put(const std::string& p, const std::vector<uint8_t>& b) {
    FILE* f = fopen(p.c_str(), "wb");
    if (f) {
        if (!b.empty()) fwrite(b.data(), 1, b.size(), f);
        fclose(f);
    }
}

static void test_files() {
    char tmpl[] = "/tmp/yexp_loadscreen_testXXXXXX";
    const char* d = mkdtemp(tmpl);
    CHECK(d != nullptr);
    if (!d) return;
    g_tmp = d;
    const std::string game = g_tmp + "/game";
    mkdir(game.c_str(), 0777);
    CHECK(boot_picture_path(game, nullptr).empty());  // no meta folder
    mkdir((game + "/META").c_str(), 0777);
    CHECK(boot_picture_path(game, nullptr).empty());  // no picture
    std::vector<uint8_t> t = header(2, 1, 1, 24, 0);
    add(t, {1, 2, 3});
    put(game + "/META/BootTvTex.TGA", t);
    const std::string found = boot_picture_path(game, nullptr);
    // either case (a case-insensitive disk, as the SD card's FAT or APFS, finds the asked spelling directly)
    CHECK(found == game + "/META/BootTvTex.TGA" || found == game + "/META/bootTvTex.tga" ||
          found == game + "/meta/bootTvTex.tga");
    CHECK(boot_picture_path(game, "/x/y.tga") == "/x/y.tga");  // the override wins
    CHECK(boot_picture_path(game, "") == found);               // an empty override does not
    CHECK(boot_picture_path("", nullptr).empty());
    CHECK(find_child(game, "nothing").empty());
    CHECK(same_name("bootTvTex.tga", "BOOTTVTEX.TGA") && same_name("meta", "Meta") && !same_name("meta", "metax") &&
          !same_name("bootDrcTex.tga", "bootTvTex.tga"));
    std::vector<uint8_t> bytes;
    CHECK(read_file(found, bytes) && bytes == t);
    Image im;
    CHECK(decode_tga(bytes.data(), bytes.size(), im) && px(im, 0, 0, 3, 2, 1));
    put(game + "/empty.tga", {});
    CHECK(!read_file(game + "/empty.tga", bytes) && bytes.empty());
    CHECK(!read_file(game + "/missing.tga", bytes));
    // exact names are found without listing the folder
    const std::string game2 = g_tmp + "/g2";
    mkdir(game2.c_str(), 0777);
    mkdir((game2 + "/meta").c_str(), 0777);
    put(game2 + "/meta/bootTvTex.tga", t);
    CHECK(boot_picture_path(game2, nullptr) == game2 + "/meta/bootTvTex.tga");
    // another file of the folder is not taken
    const std::string game3 = g_tmp + "/g3";
    mkdir(game3.c_str(), 0777);
    mkdir((game3 + "/meta").c_str(), 0777);
    put(game3 + "/meta/bootDrcTex.tga", t);
    CHECK(boot_picture_path(game3, nullptr).empty());
    std::string cmd = "rm -rf '" + g_tmp + "'";
    CHECK(system(cmd.c_str()) == 0);
}

static void test_state() {
    State s;
    CHECK(s.phase == Phase::Off && !s.active() && !s.boot_picture());
    CHECK(!s.present(false, 1));  // off: never drawn
    s.start(false, true);
    CHECK(s.phase == Phase::Off);
    s.start(true, false);
    CHECK(s.phase == Phase::Off);
    s.boot_finished();
    CHECK(s.phase == Phase::Off);  // finishing does not turn it on
    s.start(true, true);
    CHECK(s.phase == Phase::Boot && s.active() && s.boot_picture());
    s.boot_finished();
    CHECK(s.phase == Phase::Hold && s.active() && !s.boot_picture());
    CHECK(s.present(false, 1) && s.present(false, 2) && s.heldFrames == 2);
    CHECK(!s.present(true, 3));  // the first game picture
    CHECK(s.phase == Phase::Done && s.doneFrame == 3 && !s.active());
    CHECK(!s.present(false, 4) && s.heldFrames == 2);  // never again, even on black frames after
    s.boot_finished();
    CHECK(s.phase == Phase::Done);
    // a game picture while still in Boot ends it too
    State b;
    b.start(true, true);
    CHECK(!b.present(true, 7) && b.phase == Phase::Done && b.doneFrame == 7 && b.heldFrames == 0);
    // Boot presents without a picture draw it
    State c;
    c.start(true, true);
    CHECK(c.present(false, 1) && c.heldFrames == 1 && c.phase == Phase::Boot);
    CHECK(std::string(phase_name(Phase::Off)) == "off" && std::string(phase_name(Phase::Boot)) == "boot" &&
          std::string(phase_name(Phase::Hold)) == "hold" && std::string(phase_name(Phase::Done)) == "done");
}

int main() {
    test_word();
    test_tga_true_colour();
    test_tga_grey_and_mapped();
    test_tga_rle();
    test_tga_bad();
    test_fit();
    test_bar();
    test_files();
    test_state();
    std::printf("test_loadscreen: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
