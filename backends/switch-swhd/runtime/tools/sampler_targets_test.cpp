// (yoshi-exp) runtime/src/platform/sampler_targets.h: the Switch sampler's list without exited threads. Synthetic.
#include "platform/sampler_targets.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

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
    puts("sampler_targets: ok");
    return 0;
}
