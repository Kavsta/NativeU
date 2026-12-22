// nxm4: texture byte budget victim selection on synthetic entries.
#include "runtime/tex_budget.h"

#include <cstdio>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

int main() {
    using namespace nwii::runtime::texbudget;
    std::vector<Entry> e = {{100, 40, 1}, {10, 40, 2}, {50, 40, 3}, {190, 40, 4}};
    CHECK(pick_victims(e, 0, 200, 120).empty());       // off
    CHECK(pick_victims(e, 160, 200, 120).empty());     // exactly at the budget
    auto v = pick_victims(e, 100, 200, 120);           // 160 -> must free >= 60: the two oldest
    CHECK(v.size() == 2 && v[0] == 2 && v[1] == 3);
    v = pick_victims(e, 40, 200, 120);                 // wants 120 freed, but id 1 (used 100) is only 100 swaps old
    CHECK(v.size() == 2 && v[0] == 2 && v[1] == 3);
    v = pick_victims(e, 40, 300, 120);                 // later: id 1 evictable, id 4 (used 190) is 110 old: kept
    CHECK(v.size() == 3 && v[2] == 1);
    CHECK(pick_victims({}, 10, 5, 1).empty());
    std::vector<Entry> tie = {{5, 10, 9}, {5, 10, 3}};  // equal age: lower id first, deterministic
    v = pick_victims(tie, 10, 500, 1);
    CHECK(v.size() == 1 && v[0] == 3);
    if (g_failures == 0) std::printf("tex_budget_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}
