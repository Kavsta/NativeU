// SPDX-License-Identifier: MPL-2.0
// (yoshi-exp) runtime/src/platform/sampler_targets.h: the Switch sampler's list without exited threads. Synthetic.
#include "platform/sampler_targets.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>

#define CHECK(x)                                                              \
    do {                                                                      \
        if (!(x)) {                                                           \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

struct T {
    int id;
    bool gone;
};

int main() {
    auto gone = [](const T& t) { return t.gone; };
    {
        T a[6] = {{0, false}, {1, true}, {2, false}, {3, true}, {4, true}, {5, false}};
        const int n = thread_sampler::compact_targets(a, 6, gone);
        CHECK(n == 3);
        CHECK(a[0].id == 0 && a[1].id == 2 && a[2].id == 5);  // order kept
    }
    {
        T a[3] = {{0, true}, {1, true}, {2, true}};
        CHECK(thread_sampler::compact_targets(a, 3, gone) == 0);
        T b[3] = {{0, false}, {1, false}, {2, false}};
        CHECK(thread_sampler::compact_targets(b, 3, gone) == 3 && b[2].id == 2);
        CHECK(thread_sampler::compact_targets(b, 0, gone) == 0);
        T c[2] = {{7, true}, {8, false}};
        CHECK(thread_sampler::compact_targets(c, 2, gone) == 1 && c[0].id == 8);
    }
    {
        thread_sampler::FailStreak f;
        for (uint32_t i = 1; i < thread_sampler::kDropAfter; i++) CHECK(!f.fail());
        CHECK(f.fail());  // the kDropAfter-th failure in a row drops it
        thread_sampler::FailStreak g;
        CHECK(!g.fail() && !g.fail());
        g.ok();  // a success in between resets the run of failures
        CHECK(!g.fail() && !g.fail() && g.fail());
        CHECK(thread_sampler::kDropAfter == 3);
    }
    {  // (base/p8) thread filter
        using thread_sampler::tag_selected;
        CHECK(tag_selected("game", nullptr) && tag_selected("game", "") && tag_selected(nullptr, nullptr));
        CHECK(tag_selected("game", "game,render") && tag_selected("render", "game,render"));
        CHECK(!tag_selected("gfl::ShadowMap:", "game,render") && !tag_selected(nullptr, "game"));
        CHECK(tag_selected("{SYS Thread Def", "game,{SYS Thread Def") && tag_selected("renderer2", "render"));  // prefixes
        CHECK(!tag_selected("ga", "game") && !tag_selected("ue3render", "render"));
        CHECK(!tag_selected("x", ",") && tag_selected("game", ",game") && tag_selected("game", "x,,game"));
    }
    {  // (base/p8) hitch threshold against the pace
        using thread_sampler::hitch_threshold_ns;
        CHECK(hitch_threshold_ns(34, 0) == 34'000'000ull);
        CHECK(hitch_threshold_ns(34, 1) == 34'000'000ull);         // 60 fps: 25 ms pace < 34
        CHECK(hitch_threshold_ns(34, 2) == 50'049'999ull);         // 30 fps map: 1.5 x 33.37 ms
        CHECK(hitch_threshold_ns(60, 2) == 60'000'000ull);
        CHECK(hitch_threshold_ns(20, 1) == 25'024'999ull);
        CHECK(thread_sampler::kVblankNs == 16'683'333ull);
    }
    CHECK(thread_sampler::round_interval_ns(4) == 1'000'000ull && thread_sampler::round_interval_ns(8) == 1'000'000ull &&
          thread_sampler::round_interval_ns(9) == 5'000'000ull);
    puts("sampler_targets: ok");
    return 0;
}
