// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Host unit test of yexp/yexp_route: the parser and the swap -> buttons rule. Arguments: route files that must parse.
//   c++ -std=c++20 -DYEXP_ROUTE_TEST runtime/tools/yexp_route_test.cpp runtime/src/yexp/yexp_route.cpp -o t && ./t runtime/src/yexp/routes/*.txt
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
