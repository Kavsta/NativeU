// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Host unit test of yexp/yexp_route: the parser and the swap -> buttons rule. Arguments: route files that must parse.
//   c++ -std=c++20 -DYEXP_ROUTE_TEST runtime/tools/yexp_route_test.cpp runtime/src/yexp/yexp_route.cpp -o t && ./t titles/yoshi/routes/*.txt
#include <cstdio>
#include <fstream>
#include <sstream>

#include "../src/scbl/pad.h"
#include "../src/yexp/yexp_route.h"

static int g_fail = 0, g_n = 0;
#define CHECK(x) do { g_n++; if (!(x)) { g_fail++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

int main(int argc, char** argv) {
    using namespace yexp;
    RoutePlan p;
    CHECK(route_parse("# c\nmark m file=a/b\n10 20 A\n10 m B+LSTICK_RIGHT 5 2 # pulse\nm+3 m+6 UP\nshot m+1\ncapture 9\nopt m 1 0\n", p).empty());
    CHECK(p.marks.size() == 1 && p.steps.size() == 3 && p.shots.size() == 3);
    uint64_t f[1] = {kNotFired};
    CHECK(!route_down(p.steps[0], f, 9) && route_down(p.steps[0], f, 10) && route_down(p.steps[0], f, 19) && !route_down(p.steps[0], f, 20));
    CHECK(p.steps[1].buttons == pad::kB && p.steps[1].lx == 1.0f && p.steps[1].ly == 0.0f);
    CHECK(route_down(p.steps[1], f, 11) && !route_down(p.steps[1], f, 12) && !route_down(p.steps[1], f, 14) && route_down(p.steps[1], f, 1015));
    CHECK(!route_in_range(p.steps[2], f, 5000));  // the mark has not fired
    f[0] = 30;
    CHECK(route_in_range(p.steps[1], f, 29) && !route_in_range(p.steps[1], f, 30));  // its end mark has
    CHECK(!route_down(p.steps[2], f, 32) && route_down(p.steps[2], f, 33) && route_down(p.steps[2], f, 35) && !route_down(p.steps[2], f, 36));
    for (const char* bad : {"1 2", "1 2 Q", "1 2 A 5", "1 2 A 5 5", "1 2 A 5 0", "1 2 A 0 0", "x 2 A", "x+1 2 A\nmark x file=a", "mark x",
                            "mark x file=", "mark 5 file=a", "mark x file=a\nmark x file=b", "shot", "shot z", "capture", "opt 1 2", "opt 1 2 3", "opt z 1 0", "1 2 LSTICK_FOO", "-1 2 A"})
        CHECK(!route_parse(bad, p).empty());
    // (yshgather2) poke / peek
    CHECK(route_parse("mark lv file=stage/\npoke 0 lv+5 0x102E02D0 E0\npoke lv 300 102E02D4 0xFFFFFFFF\npeek 3 0x102E0000 16\n", p).empty());
    CHECK(p.pokes.size() == 2 && p.shots.size() == 1);
    CHECK(p.pokes[0].addr == 0x102E02D0u && p.pokes[0].value == 0xE0u && p.pokes[1].value == 0xFFFFFFFFu);
    CHECK(p.shots[0].kind == 'p' && p.shots[0].n == 16 && p.shots[0].addr == 0x102E0000u);
    {
        uint64_t g[1] = {kNotFired};
        CHECK(route_poke_active(p.pokes[0], g, 0) && route_poke_active(p.pokes[0], g, 100000));  // end mark not fired: open
        CHECK(!route_poke_active(p.pokes[1], g, 10));  // start mark not fired
        g[0] = 50;
        CHECK(route_poke_active(p.pokes[0], g, 54) && !route_poke_active(p.pokes[0], g, 55));
        CHECK(!route_poke_active(p.pokes[1], g, 49) && route_poke_active(p.pokes[1], g, 50) && route_poke_active(p.pokes[1], g, 299) &&
              !route_poke_active(p.pokes[1], g, 300));
    }
    CHECK(route_parse("poke 0 10 4FFFFFFC 1\npeek 0 4FFFFC00 256\npeek 0 10000000 1", p).empty());
    CHECK(route_parse("poke 0 10 0x102e02d0 0xe0f", p).empty() && p.pokes.size() == 1 && p.pokes[0].addr == 0x102E02D0u &&
          p.pokes[0].value == 0xE0Fu);
    for (const char* bad : {"poke 0 10 102E02D2 1", "poke 0 10 0FFFFFFC 1", "poke 0 10 50000000 1", "poke 0 10 102E02D0",
                            "poke 0 10 102E02D0 1 2", "poke 0 10 0x 1", "poke 0 10 102E02D0 0x", "poke 0 10 102E02D0 123456789", "poke 0 10 1G2E02D0 1",
                            "poke z 10 102E02D0 1", "peek 0 102E0000 0", "peek 0 102E0000 257", "peek 0 4FFFFFFC 2",
                            "peek 0 102E0001 1", "peek 0 102E0000", "peek z 102E0000 1"})
        CHECK(!route_parse(bad, p).empty());
    // (asa-light2) TOUCH@x,y: the GamePad touch screen held, alone or with buttons
    CHECK(route_parse("5 9 TOUCH@0.705,0.623\n10 12 A+TOUCH@.25,1\n20 30 TOUCH@0,0 4 1\n", p).empty());
    CHECK(p.steps.size() == 3 && p.steps[0].touch && p.steps[0].buttons == 0);
    CHECK(p.steps[0].tx > 0.7049f && p.steps[0].tx < 0.7051f && p.steps[0].ty > 0.6229f && p.steps[0].ty < 0.6231f);
    CHECK(p.steps[1].touch && p.steps[1].buttons == pad::kA && p.steps[1].tx == 0.25f && p.steps[1].ty == 1.0f);
    CHECK(p.steps[2].touch && p.steps[2].tx == 0.0f && p.steps[2].ty == 0.0f && p.steps[2].period == 4);
    CHECK(!p.steps[0].lx && !p.steps[0].ly && !p.steps[0].rx && !p.steps[0].ry);
    {  // route_apply: the touch while its step is down, the last step down wins, buttons or'ed
        uint64_t none[1] = {kNotFired};
        pad::State st;
        route_apply(p, none, 4, st);
        CHECK(!st.touch && st.buttons == 0);
        route_apply(p, none, 5, st);
        CHECK(st.touch && st.tx == p.steps[0].tx && st.ty == p.steps[0].ty && st.buttons == 0);
        st = pad::State{};
        route_apply(p, none, 9, st);
        CHECK(!st.touch);
        st = pad::State{};
        route_apply(p, none, 11, st);
        CHECK(st.touch && st.tx == 0.25f && st.ty == 1.0f && st.buttons == pad::kA);
        st = pad::State{};
        route_apply(p, none, 21, st);  // the 4 / 1 pulse: up in its second swap
        CHECK(!st.touch);
        route_apply(p, none, 24, st);
        CHECK(st.touch && st.tx == 0.0f && st.ty == 0.0f);
        RoutePlan two;
        CHECK(route_parse("1 9 B\n1 9 TOUCH@0.1,0.2\n1 9 TOUCH@0.3,0.4\n", two).empty());
        st = pad::State{};
        route_apply(two, none, 2, st);
        CHECK(st.touch && st.tx == 0.3f && st.ty == 0.4f && st.buttons == pad::kB);
        RoutePlan press;  // a button step alone: no touch
        CHECK(route_parse("1 9 B\n", press).empty());
        st = pad::State{};
        route_apply(press, none, 2, st);
        CHECK(!st.touch && st.buttons == pad::kB);
        RoutePlan sticks;  // sticks through route_apply: each axis from the last step down that sets it
        CHECK(route_parse("1 9 LSTICK_LEFT\n1 9 LSTICK_RIGHT+RSTICK_UP\n1 9 RSTICK_DOWN\n20 29 A\n", sticks).empty());
        st = pad::State{};
        route_apply(sticks, none, 2, st);
        CHECK(st.lx == 1 && st.ly == 0 && st.rx == 0 && st.ry == -1 && !st.touch && st.buttons == 0);
        st = pad::State{};
        route_apply(sticks, none, 21, st);
        CHECK(st.lx == 0 && st.ry == 0 && st.buttons == pad::kA);
    }
    CHECK(route_parse("1 2 A", p).empty() && !p.steps[0].touch);  // no TOUCH: no touch
    for (const char* bad : {"1 2 TOUCH@", "1 2 TOUCH@0.5", "1 2 TOUCH@0.5,", "1 2 TOUCH@,0.5", "1 2 TOUCH@1.01,0", "1 2 TOUCH@0,2",
                            "1 2 TOUCH@-0.1,0", "1 2 TOUCH@0.5,0.5,0.5", "1 2 TOUCH@0..5,0", "1 2 TOUCH@.,0", "1 2 TOUCH@0.5,0.5+TOUCH@0,0",
                            "1 2 TOUCH0.5,0.5", "1 2 touch@0.5,0.5", "1 2 TOUCH@1e-1,0", "1 2 TOUCH@0.1234567,0"})
        CHECK(!route_parse(bad, p).empty());
    for (int i = 1; i < argc; i++) {
        std::ifstream in(argv[i]);
        std::stringstream s;
        s << in.rdbuf();
        const std::string e = route_parse(s.str(), p);
        if (!e.empty()) printf("%s: %s\n", argv[i], e.c_str());
        CHECK(in && e.empty() && !p.steps.empty());
    }
    printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail != 0;
}
