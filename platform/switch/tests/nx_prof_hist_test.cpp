// nxbest3: profiler histogram + TSV rows (nx/prof_hist.h), synthetic PCs.
#undef NDEBUG
#include "nx/prof_hist.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using namespace nwii::nx::prof;
    PcHist h(64);
    for (int i = 0; i < 50; ++i) h.add(0x1000);
    for (int i = 0; i < 30; ++i) h.add(0x2004);
    for (int i = 0; i < 30; ++i) h.add(0x2000);
    h.add(0);
    require(h.samples() == 111 && h.zero() == 1, "every sample counted, zero PCs apart");
    auto top = h.top(2);
    require(top.size() == 2 && top[0].pc == 0x1000 && top[0].count == 50 && top[1].pc == 0x2000 && top[1].count == 30,
            "top sorted by count, ties by PC");
    PcHist small(64);
    for (uint64_t pc = 4; pc <= 4 * 200; pc += 4) small.add(pc);
    require(small.samples() == 200 && small.dropped() >= 200 - 64 && small.top(1000).size() <= 64,
            "a full table drops, never grows");
    char buf[512] = {};
    std::FILE* f = fmemopen(buf, sizeof buf, "w");
    require(f != nullptr, "fmemopen");
    PcHist r(64);
    for (int i = 0; i < 3; ++i) r.add(0x8000 + 0x40);
    r.add(0x10);
    const size_t rows = write_rows(f, "guest", r, 0x8000, 10);
    std::fclose(f);
    require(rows == 2 && std::strstr(buf, "guest\t0x40\t3\t750\n") != nullptr && std::strstr(buf, "guest\t!0x10\t1\t250\n"),
            "rows relative to the base, below-base PCs absolute with '!'");
    require(enabled("1") && !enabled("0") && !enabled(nullptr), "NWIIU_NX_PROF");
    require(sample_hz(nullptr) == 1000 && sample_hz("10") == 50 && sample_hz("99999") == 4000, "rate clamp");
    require(every_swaps(nullptr) == 300 && every_swaps("5") == 30, "window clamp");
    // nxover: rows / LR words and the #window extras
    require(guest_rows(nullptr) == 1000 && guest_rows("10") == 50 && guest_rows("99999") == 16384 && guest_rows("2000") == 2000,
            "rows clamp");
    require(lr_enabled("1") && !lr_enabled("0") && !lr_enabled(nullptr), "NWIIU_NX_PROF_LR");
    require(lr_enabled("2") && render_lr_enabled("2") && !render_lr_enabled("1") && !render_lr_enabled(nullptr),
            "NWIIU_NX_PROF_LR=2: guest + render LR");
    char ex[128];
    window_extra(ex, sizeof ex, small, h);
    char want[128];
    std::snprintf(want, sizeof want, " dropped=%llu/0 zero=0/1", static_cast<unsigned long long>(small.dropped()));
    require(std::strcmp(ex, want) == 0, "window extras: dropped and zero per thread");
    h.clear();
    require(h.samples() == 0 && h.top(5).empty(), "clear");
    std::puts("nx_prof_hist_test OK");
    return 0;
}
