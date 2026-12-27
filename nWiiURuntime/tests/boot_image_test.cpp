// bootimg: TGA decode (raw + RLE, 8/16/24/32 bpp, colour-mapped, both origins), letterbox fit, folder lookup.
// Synthetic TGAs only: no game picture is stored in the repo.
#include "runtime/boot_image.h"

#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace nwii::runtime::bootimg;
namespace fs = std::filesystem;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static std::vector<uint8_t> header(uint8_t type, int w, int h, int bpp, uint8_t desc, uint8_t cmtype = 0, int cmlen = 0, int cmbits = 0) {
    std::vector<uint8_t> v(18, 0);
    v[1] = cmtype; v[2] = type;
    v[5] = uint8_t(cmlen & 255); v[6] = uint8_t(cmlen >> 8); v[7] = uint8_t(cmbits);
    v[12] = uint8_t(w & 255); v[13] = uint8_t(w >> 8); v[14] = uint8_t(h & 255); v[15] = uint8_t(h >> 8);
    v[16] = uint8_t(bpp); v[17] = desc;
    return v;
}
static void put(std::vector<uint8_t>& v, std::initializer_list<int> b) { for (int x : b) v.push_back(uint8_t(x)); }

int main() {
    Image im;
    // 2x2 24-bit, bottom-left origin: file rows are bottom first. BGR order.
    {
        auto t = header(2, 2, 2, 24, 0);
        put(t, {0, 0, 255, 0, 255, 0});      // bottom row: red, green
        put(t, {255, 0, 0, 255, 255, 255});  // top row: blue, white
        CHECK(decode_tga(t.data(), t.size(), im));
        CHECK(im.w == 2 && im.h == 2 && im.valid());
        CHECK(im.rgba[0] == 0 && im.rgba[1] == 0 && im.rgba[2] == 255);      // (0,0) top-left = blue
        CHECK(im.rgba[4] == 255 && im.rgba[5] == 255 && im.rgba[6] == 255);  // top-right white
        CHECK(im.rgba[8] == 255 && im.rgba[9] == 0 && im.rgba[10] == 0);     // bottom-left red
        CHECK(im.rgba[12 + 1] == 255 && im.rgba[3] == 255);                  // bottom-right green, alpha forced
    }
    // top-left origin flag (0x20), 32-bit with garbage alpha
    {
        auto t = header(2, 2, 1, 32, 0x20);
        put(t, {1, 2, 3, 0, 4, 5, 6, 7});
        CHECK(decode_tga(t.data(), t.size(), im));
        CHECK(im.rgba[0] == 3 && im.rgba[1] == 2 && im.rgba[2] == 1 && im.rgba[3] == 255);
        CHECK(im.rgba[4] == 6 && im.rgba[7] == 255);
    }
    // RLE 24-bit: run of 3 + raw packet of 1, top-left
    {
        auto t = header(10, 2, 2, 24, 0x20);
        put(t, {0x82, 10, 20, 30});          // run of 3 pixels BGR 10,20,30
        put(t, {0x00, 1, 2, 3});             // raw 1 pixel
        CHECK(decode_tga(t.data(), t.size(), im));
        CHECK(im.rgba[0] == 30 && im.rgba[1] == 20 && im.rgba[2] == 10);
        CHECK(im.rgba[8] == 30);
        CHECK(im.rgba[12] == 3 && im.rgba[13] == 2 && im.rgba[14] == 1);
    }
    // RLE overrun, truncation, bad type, zero size, oversize
    {
        auto t = header(10, 2, 1, 24, 0x20);
        put(t, {0x83, 1, 2, 3});             // 4 pixels into 2
        CHECK(!decode_tga(t.data(), t.size(), im));
        auto u = header(2, 4, 4, 24, 0);
        put(u, {1, 2, 3});
        CHECK(!decode_tga(u.data(), u.size(), im));
        auto b = header(7, 1, 1, 24, 0); put(b, {1, 2, 3});
        CHECK(!decode_tga(b.data(), b.size(), im));
        auto z = header(2, 0, 1, 24, 0);
        CHECK(!decode_tga(z.data(), z.size(), im));
        auto big = header(2, 5000, 1, 24, 0);
        CHECK(!decode_tga(big.data(), big.size(), im));
        CHECK(!decode_tga(nullptr, 0, im));
    }
    // grey 8-bit and 16-bit A1R5G5B5
    {
        auto g = header(3, 2, 1, 8, 0x20); put(g, {10, 200});
        CHECK(decode_tga(g.data(), g.size(), im));
        CHECK(im.rgba[0] == 10 && im.rgba[1] == 10 && im.rgba[4] == 200);
        auto s = header(2, 1, 1, 16, 0x20); put(s, {0x1F, 0x00});  // blue 31
        CHECK(decode_tga(s.data(), s.size(), im));
        CHECK(im.rgba[0] == 0 && im.rgba[2] == 255);
    }
    // colour-mapped 8-bit, 2-entry 24-bit palette
    {
        auto c = header(1, 2, 1, 8, 0x20, 1, 2, 24);
        put(c, {0, 0, 255, 255, 0, 0});  // idx0 = red (BGR 0,0,255), idx1 = blue
        put(c, {1, 0});
        CHECK(decode_tga(c.data(), c.size(), im));
        CHECK(im.rgba[0] == 0 && im.rgba[2] == 255);
        CHECK(im.rgba[4] == 255 && im.rgba[6] == 0);
        auto bad = header(1, 1, 1, 8, 0x20, 1, 1, 24); put(bad, {0, 0, 0, 5});  // index 5 out of range
        CHECK(!decode_tga(bad.data(), bad.size(), im));
    }
    // fit_rect: 16:9 into 16:9 / 4:3 / 21:9 / 2x
    {
        auto r = fit_rect(1280, 720, 1280, 720);
        CHECK(r.x == 0 && r.y == 0 && r.w == 1280 && r.h == 720);
        r = fit_rect(1280, 720, 1024, 768);  // pillar... letterbox top/bottom
        CHECK(r.x == 0 && r.w == 1024 && r.h == 576 && r.y == 96);
        r = fit_rect(1280, 720, 2560, 1080);  // pillarbox
        CHECK(r.h == 1080 && r.w == 1920 && r.x == 320 && r.y == 0);
        r = fit_rect(1280, 720, 2560, 1440);
        CHECK(r.w == 2560 && r.h == 1440);
        r = fit_rect(0, 0, 100, 50);
        CHECK(r.w == 100 && r.h == 50);
    }
    // letterbox_rgba: identity, bars black/opaque, centre pixel colour kept
    {
        Image c; c.w = 4; c.h = 2; c.rgba.assign(4 * 2 * 4, 255);
        for (size_t i = 0; i < c.rgba.size(); i += 4) { c.rgba[i] = 200; c.rgba[i + 1] = 100; c.rgba[i + 2] = 50; }
        auto same = letterbox_rgba(c, 4, 2);
        CHECK(same == c.rgba);
        auto lb = letterbox_rgba(c, 8, 8);  // 8x4 picture in 8x8: bars rows 0-1 and 6-7
        CHECK(lb.size() == 8 * 8 * 4);
        CHECK(lb[0] == 0 && lb[3] == 255);
        CHECK(lb[(7 * 8 + 3) * 4] == 0 && lb[(7 * 8 + 3) * 4 + 3] == 255);
        const uint8_t* mid = &lb[(4 * 8 + 4) * 4];
        CHECK(mid[0] == 200 && mid[1] == 100 && mid[2] == 50);
        Image none;
        auto bl = letterbox_rgba(none, 3, 3);
        CHECK(bl.size() == 36 && bl[0] == 0 && bl[3] == 255);
    }
    // enabled(): default on, "0" off
    CHECK(enabled(nullptr)); CHECK(enabled("")); CHECK(enabled("1")); CHECK(!enabled("0"));
    // folder lookup, case-insensitive meta/ and file name, override path
    {
        const fs::path root = fs::temp_directory_path() / "nps5_bootimg_test";
        std::error_code ec; fs::remove_all(root, ec);
        fs::create_directories(root / "Meta");
        auto t = header(2, 1, 1, 24, 0x20); put(t, {0, 0, 255});
        { std::ofstream f(root / "Meta" / "BOOTTVTEX.TGA", std::ios::binary); f.write(reinterpret_cast<const char*>(t.data()), std::streamsize(t.size())); }
        Image fi;
        CHECK(!find_in_folder(root).empty());
        CHECK(load_from_folder(root, fi));
        CHECK(fi.w == 1 && fi.rgba[0] == 255 && fi.rgba[2] == 0);
        CHECK(!load_from_folder(root / "nope", fi));
        const auto p = (root / "Meta" / "BOOTTVTEX.TGA").string();
        CHECK(load_from_folder(fs::path{}, fi, p.c_str()));
        { std::ofstream f(root / "Meta" / "BOOTTVTEX.TGA", std::ios::binary); f << "garbage"; }
        CHECK(!load_from_folder(root, fi));
        fs::remove_all(root, ec);
    }
    // early boot picture (bounce49b): ordering / handoff rules
    {
        CHECK(presenter_handoff(false, false) == HandoffAction::Create);
        CHECK(presenter_handoff(false, true) == HandoffAction::Create);
        CHECK(presenter_handoff(true, false) == HandoffAction::Adopt);            // standalone presenter reused
        CHECK(presenter_handoff(true, true) == HandoffAction::DestroyThenCreate);  // shared SDL_GPU device needs its own
        CHECK(early_should_run(true, nullptr, false));
        CHECK(early_should_run(true, "1", false));
        CHECK(!early_should_run(true, "0", false));    // NWIIU_BOOT_IMAGE=0
        CHECK(!early_should_run(false, nullptr, false));  // scripted rig run / NWIIU_SPLASH=0: no splash at all
        CHECK(!early_should_run(true, nullptr, true));    // only once
        CHECK(late_poll_should_load(false, 0));
        CHECK(!late_poll_should_load(true, 0));  // early step already provided the picture
        CHECK(!late_poll_should_load(false, 2));
        CHECK(shown_line(-1, "early").empty());
        CHECK(shown_line(1234, "early") == "BOOT-IMAGE shown +1234ms (early)");
        // the early path = folder load + letterbox on a synthetic 4:3 picture: bars left/right, opaque
        std::error_code ec;
        fs::path root = fs::temp_directory_path() / "nps5_bootimg_early_test";
        fs::remove_all(root, ec);
        fs::create_directories(root / "meta", ec);
        auto t = header(2, 4, 3, 24, 0x20);
        for (int i = 0; i < 12; ++i) put(t, {10, 200, 30});
        { std::ofstream f(root / "meta" / "bootTvTex.tga", std::ios::binary); f.write(reinterpret_cast<const char*>(t.data()), std::streamsize(t.size())); }
        Image e;
        CHECK(load_from_folder(root, e));
        const auto px = letterbox_rgba(e, 1280, 720);
        CHECK(px.size() == size_t{1280} * 720 * 4);
        CHECK(px[3] == 255 && px[0] == 0);                       // left bar black, opaque
        CHECK(px[(size_t{360} * 1280 + 640) * 4 + 1] > 150);     // centre = picture (green)
        fs::remove_all(root, ec);
    }
    if (g_fail == 0) std::puts("boot_image_test ok");
    return g_fail == 0 ? 0 : 1;
}
