// macyoshi-recompimpl: runtime/exit_causes_line.h ("exits:" line, NWIIU_EXIT_CAUSES=1 on the desktop runner).
#undef NDEBUG
#include "runtime/exit_causes_line.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace el = nwii::runtime::exitline;

namespace {
int g_failures = 0;
void require(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

struct Causes {  // same field names as runtime::Executor::ExitCauses
    uint64_t ret{}, ctr{}, after_import{}, other{}, imports{}, end_budget{}, end_other{}, stale_entries{};
};
}  // namespace

int main() {
    Causes prev{}, now{};
    prev.ret = 1000; prev.ctr = 200; prev.after_import = 30; prev.other = 4; prev.imports = 50;
    prev.end_budget = 6; prev.end_other = 7; prev.stale_entries = 8;
    now = prev;
    now.ret += 300 * 100;          // 100 per frame over 300 frames
    now.ctr += 300 * 20;
    now.after_import += 300 * 3;
    now.other += 300 * 7;
    now.imports += 300 * 11;
    now.end_budget += 300 * 2;
    now.end_other += 300 * 5;
    now.stale_entries += 300 * 9;

    require(el::dispatches(now) - el::dispatches(prev) == 300u * 130u, "dispatches = ret + ctr + after_import + other");
    const std::string l = el::line(600, 300, now, prev);
    std::printf("  %s\n", l.c_str());
    require(l.rfind("exits: swap=600 ", 0) == 0, "prefix and swap");
    require(has(l, " dispatch_f=130 "), "dispatch_f per frame");
    require(has(l, " ret_f=100 "), "ret_f");
    require(has(l, " ctr_f=20 "), "ctr_f");
    require(has(l, " after_import_f=3 "), "after_import_f");
    require(has(l, " other_f=7 "), "other_f");
    require(has(l, " imports_f=11 "), "imports_f");
    require(has(l, " end_budget_f=2 "), "end_budget_f");
    require(has(l, " end_other_f=5 "), "end_other_f");
    require(has(l, " stale_entries_f=9"), "stale_entries_f");

    // frames == 0 must not divide by zero: the raw window delta is printed
    const std::string z = el::line(7, 0, now, prev);
    require(has(z, " ret_f=30000 "), "frames 0 -> divide by 1");

    // a reset counter (now < prev) prints 0, not a wrapped huge number
    Causes reset{};
    const std::string r = el::line(900, 300, reset, now);
    require(has(r, " dispatch_f=0 ") && has(r, " ret_f=0 ") && has(r, " stale_entries_f=0"), "reset window = 0");
    require(el::delta(5, 9) == 0 && el::delta(9, 5) == 4, "delta saturates at 0");

    std::printf("%s\n", g_failures == 0 ? "PASS" : "FAILURES");
    return g_failures == 0 ? 0 : 1;
}
