// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Host unit test of gfx/deko/gpucut.h (yexpgpucut): the words, the census split's labels, the present pass's picture
// place and the window-coverage rule (YEXP_PRESENT_TRIM), and the copy-destination diagnostic (YEXP_COPY_DEAD).
//   c++ -std=c++20 -Wall -Wextra runtime/tools/yexp_gpucut_test.cpp -o t && ./t
#include <cstdio>
#include <cstring>

#include "../src/gfx/deko/gpucut.h"

static int g_fail = 0, g_n = 0;
#define CHECK(x) do { g_n++; if (!(x)) { g_fail++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

// the present pass's place as backend.cpp draw_picture computed it before gpucut (the reference)
static gpucut::Rect old_place(uint32_t width, uint32_t height, uint32_t winW, uint32_t winH, bool corner) {
    const float a = float(width) / float(height);
    const int areaW = corner ? int(winW) / 3 : int(winW), areaH = int(winH);
    int w = areaW, h = int(float(areaW) / a);
    if (h > areaH) {
        h = areaH;
        w = int(float(areaH) * a);
    }
    const int margin = corner ? int(winH) / 40 : 0;
    gpucut::Rect r;
    r.x = corner ? int(winW) - w - margin : (int(winW) - w) / 2;
    r.y = corner ? int(winH) - h - margin : (int(winH) - h) / 2;
    r.w = w;
    r.h = h;
    return r;
}
static bool same(const gpucut::Rect& a, const gpucut::Rect& b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

int main() {
    using namespace gpucut;
    // ---- words
    CHECK(word_on("1"));
    CHECK(!word_on(nullptr) && !word_on("") && !word_on("0") && !word_on("2") && !word_on("10") && !word_on("on"));

    // ---- census split labels
    CHECK(!strcmp(wait_label(FullWhy::TransferAfter), "wait: copies"));
    CHECK(!strcmp(wait_label(FullWhy::TransferBefore), "wait: before a copy"));
    CHECK(!strcmp(wait_label(FullWhy::UploadsAfter), "wait: uploads"));
    CHECK(!strcmp(wait_label(FullWhy::Other), "wait: full barrier"));
    CHECK(!strcmp(after_label(false, "draw 1280x720 color 26"), "after a full barrier"));  // word off: as before
    CHECK(!strcmp(after_label(true, "draw 1280x720 color 26"), "draw 1280x720 color 26"));
    CHECK(!strcmp(after_label(true, ""), "after a full barrier"));
    CHECK(!strcmp(after_label(true, nullptr), "after a full barrier"));

    // ---- the picture's place: the same as before for every size tried (draw_picture uses it word or not)
    {
        const uint32_t wins[][2] = {{1280, 720}, {1920, 1080}, {1280, 800}, {640, 480}, {854, 480}, {1, 1}};
        const uint32_t pics[][2] = {{1280, 720}, {854, 480}, {1920, 1080}, {640, 480}, {800, 450}, {1600, 900},
                                    {1, 1},      {4096, 1},  {1, 4096},   {1366, 768}, {720, 1280}, {1279, 719}};
        int checked = 0;
        for (auto& w : wins)
            for (auto& p : pics)
                for (bool corner : {false, true}) {
                    CHECK(same(picture_rect(p[0], p[1], w[0], w[1], corner), old_place(p[0], p[1], w[0], w[1], corner)));
                    checked++;
                }
        CHECK(checked == 144);
        for (uint32_t pw = 600; pw <= 2000; pw += 7)
            for (uint32_t ph = 300; ph <= 1200; ph += 11)
                if (!same(picture_rect(pw, ph, 1280, 720, false), old_place(pw, ph, 1280, 720, false))) CHECK(false);
    }
    {
        const Rect z1 = picture_rect(0, 720, 1280, 720, false), z2 = picture_rect(1280, 0, 1280, 720, false);
        CHECK(z1.x == 0 && z1.y == 0 && z1.w == 0 && z1.h == 0);
        CHECK(z2.x == 0 && z2.y == 0 && z2.w == 0 && z2.h == 0);
    }

    // ---- covers: only a picture placed at 0,0 with the window's size
    {
        const Rect r = picture_rect(1280, 720, 1280, 720, false);
        // (16:9 in 16:9: the float aspect gives 720 or 719 rows; covers says what the draw will do, either way)
        CHECK(covers_window(r, 1280, 720) == (r.x == 0 && r.y == 0 && r.w == 1280 && r.h == 720));
        CHECK(covers_window({0, 0, 1280, 720}, 1280, 720));
        CHECK(!covers_window({0, 0, 1280, 719}, 1280, 720));
        CHECK(!covers_window({0, 0, 1279, 720}, 1280, 720));
        CHECK(!covers_window({1, 0, 1280, 720}, 1280, 720));
        CHECK(!covers_window({0, 1, 1280, 720}, 1280, 720));
        CHECK(!covers_window({0, 0, 0, 0}, 0, 0));
        CHECK(!covers_window(picture_rect(640, 480, 1280, 720, false), 1280, 720));  // 4:3: bars at the sides
        CHECK(!covers_window(picture_rect(1280, 720, 1280, 720, true), 1280, 720));  // the corner picture never
        CHECK(covers_window(picture_rect(1920, 1080, 1920, 1080, false), 1920, 1080) ==
              same(picture_rect(1920, 1080, 1920, 1080, false), Rect{0, 0, 1920, 1080}));
        // Yoshi's TV buffer (1280x720) in the handheld / docked windows: what the trim relies on
        const Rect y720 = picture_rect(1280, 720, 1280, 720, false);
        printf("1280x720 in 1280x720: %d,%d %dx%d covers=%d\n", y720.x, y720.y, y720.w, y720.h, int(covers_window(y720, 1280, 720)));
        CHECK(covers_window(y720, 1280, 720));  // (YEXP_PRESENT_TRIM leaves the clear out only then)
        CHECK(covers_window(picture_rect(1280, 720, 1920, 1080, false), 1920, 1080));
        CHECK(covers_window(picture_rect(1120, 630, 1280, 720, false), 1280, 720));  // (dynamic resolution 0.875)
    }

    // ---- copy diagnostic
    {
        CopyDead d;
        int a = 0, b = 0, c = 0;
        d.copied(&a);
        CHECK(d.unread() == 1);
        d.read(&a);  // read: counted once
        d.read(&a);
        CHECK(d.t.copies == 1 && d.t.read == 1 && d.t.overwritten == 0 && d.unread() == 0);
        d.written(&a, Writer::Draw);  // overwritten after its read: nothing
        CHECK(d.t.overwritten == 0);
        d.copied(&b);
        d.written(&b, Writer::Clear);  // overwritten unread
        CHECK(d.t.overwritten == 1 && d.unread() == 0);
        CHECK(d.pending.empty());  // a written surface is forgotten (the map holds unwritten copy destinations only)
        d.copied(&c);
        d.copied(&c);  // a second copy over an unread one
        CHECK(d.t.copies == 4 && d.t.overwritten == 2 && d.unread() == 1);
        d.destroyed(&c);
        CHECK(d.t.gone == 1 && d.unread() == 0);
        d.read(&b);  // reads and writes of surfaces no copy wrote: nothing
        d.written(&b, Writer::Clear);
        d.destroyed(&b);
        d.read(nullptr);
        d.written(nullptr, Writer::Draw);
        d.copied(nullptr);
        CHECK(d.t.copies == 4 && d.t.read == 1 && d.t.overwritten == 2 && d.t.gone == 1);
        CHECK(d.t.by[size_t(Writer::Clear)] == 1 && d.t.by[size_t(Writer::Copy)] == 1 && d.t.by[size_t(Writer::Draw)] == 0);
        // copy_surface's order: transfer_end's write first, then the copy note
        d.copied(&a);
        CHECK(d.written(&a, Writer::Transfer));  // (transfer_end of the next copy into a: reported dead once)
        CHECK(!d.copied(&a));
        CHECK(d.t.overwritten == 3 && d.t.copies == 6 && d.unread() == 1 && d.t.by[size_t(Writer::Transfer)] == 1);
        CHECK(d.copied(&a));  // a copy over an unread copy: reported
        CHECK(d.t.overwritten == 4 && d.t.by[size_t(Writer::Copy)] == 2);
        d.read(&a);
        d.destroyed(&a);  // read before it went: not gone
        CHECK(d.t.gone == 1 && d.t.read == 2);
        const CopyDead::Totals t = d.take();
        CHECK(t.copies == 7 && t.read == 2 && t.overwritten == 4 && t.gone == 1);
        CHECK(d.t.by[size_t(Writer::Copy)] == 0);
        CHECK(!strcmp(writer_name(Writer::Upload), "upload") && !strcmp(writer_name(Writer::Count), "?"));
        CHECK(!d.written(&b, Writer::Upload));
        CHECK(d.t.copies == 0 && d.t.read == 0 && d.t.overwritten == 0 && d.t.gone == 0);
        // pending survives take (a copy read in the next period)
        d.copied(&b);
        d.take();
        d.read(&b);
        CHECK(d.t.read == 1);
    }
    printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
