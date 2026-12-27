#include "runtime/prewarm_skip.h"

#include <cstdio>
#include <cstring>

int main() {
    using namespace nwii::runtime;
    int bad = 0;
    const auto check = [&](bool ok, const char* m) { if (!ok) { std::printf("FAIL %s\n", m); ++bad; } };
    check(!prewarm_skip_log_enabled(nullptr), "unset is off");
    check(!prewarm_skip_log_enabled(""), "empty is off");
    check(!prewarm_skip_log_enabled("0"), "0 is off");
    check(prewarm_skip_log_enabled("1"), "1 is on");
    check(prewarm_skip_log_enabled("yes"), "other value is on");
    check(prewarm_skip_log_enabled("00"), "00 is on (only a lone 0 turns it off)");
    check(!std::strcmp(prewarm_skip_reason(false, true, true, false), "no_index"), "no index first");
    check(!std::strcmp(prewarm_skip_reason(true, true, true, false), "no_vs_id"), "zero vs id");
    check(!std::strcmp(prewarm_skip_reason(true, false, true, false), "no_ps_id"), "zero ps id");
    check(!std::strcmp(prewarm_skip_reason(true, false, false, false), "unresolved_vs_index"), "vs not indexed");
    check(!std::strcmp(prewarm_skip_reason(true, false, false, true), "unresolved_vs_or_ps"), "ps unresolved");
    if (bad) return 1;
    std::puts("prewarm_skip_test ok");
    return 0;
}
