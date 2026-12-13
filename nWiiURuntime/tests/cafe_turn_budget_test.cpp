#include "runtime/cafe_turn_budget.h"
#include <cstdio>

int main() {
    using nwii::runtime::CafeTurnBudget;
    CafeTurnBudget budget;
    unsigned failures = 0;
    const auto expect = [&](uint64_t got, uint64_t expected, const char* what) {
        if (got != expected) {
            ++failures;
            std::fprintf(stderr, "%s, got %llu expected %llu\n", what,
                         static_cast<unsigned long long>(got),
                         static_cast<unsigned long long>(expected));
        }
    };
    budget.rescheduled(0, 10, 17, 100);
    expect(budget.allowance(0, 10, 100, 1000, true), 100, "no self donation");
    expect(budget.allowance(1, 20, 100, 1000, true), 100, "different core");
    expect(budget.allowance(0, 20, 100, 1000, false), 100, "callback or pin");
    expect(budget.allowance(0, 20, 100, 1000, true), 183, "peer gets remainder");
    expect(budget.allowance(0, 20, 100, 1000, true), 100, "one use only");
    budget.rescheduled(2, 20, 1, 100);
    budget.displaced(2, 30);
    expect(budget.allowance(2, 30, 100, 1000, true), 200, "claims do not stack");
    expect(budget.allowance(2, 30, 100, 1000, true), 100, "claims cleared");
    budget.displaced(0, 10);
    expect(budget.allowance(0, 20, 100, 1000, true), 100, "only selected victim");
    expect(budget.allowance(0, 10, 100, 107, true), 107, "global limit");
    budget.displaced(0, 10);
    expect(budget.allowance(0, 10, UINT64_MAX, UINT64_MAX, true), UINT64_MAX,
           "no overflow");
    budget.rescheduled(0, 10, 0, 100);
    expect(budget.allowance(0, 20, 100, 1000, true), 100, "zero work");
    return failures ? 1 : 0;
}
