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
    // nxc0prof: thread tag, synthetic sampler, cafe0 rows and on-CPU ms/f
    require(is_c0_worker(0) && !is_c0_worker(1) && !is_c0_worker(2), "only Cafe core 0's worker is c0");
    {
        PcHist pcs(64), lrs(64);
        uint64_t failures = 0;
        int reads = 0;
        const auto read = [&](uint32_t handle, uint64_t& pc, uint64_t& lr) {
            ++reads;
            pc = 0x8100;
            lr = 0x8200;
            return handle == 7;
        };
        sample_thread(0, pcs, &lrs, failures, read);
        require(reads == 0 && failures == 0 && pcs.samples() == 0, "no c0 thread: not sampled, not a failure");
        sample_thread(9, pcs, &lrs, failures, read);
        require(failures == 1 && pcs.samples() == 0 && lrs.samples() == 0, "failed read counted, nothing added");
        sample_thread(7, pcs, &lrs, failures, read);
        sample_thread(7, pcs, nullptr, failures, read);
        require(pcs.samples() == 2 && lrs.samples() == 1, "PC always, LR only when asked");
        char out[256] = {};
        std::FILE* o = fmemopen(out, sizeof out, "w");
        require(o != nullptr, "fmemopen");
        write_rows(o, kC0Rows, pcs, 0x8000, 10);
        write_rows(o, kC0LrRows, lrs, 0x8000, 10);
        std::fclose(o);
        require(std::strcmp(out, "cafe0\t0x100\t2\t1000\ncafe0_lr\t0x200\t1\t1000\n") == 0, "cafe0 rows");
    }
    require(cpu_ms_per_frame(1000, 1000 + 192000 * 300, 19200000, 100) == 30.0, "on-CPU ms per frame");
    require(cpu_ms_per_frame(0, 500, 19200000, 100) == 0 && cpu_ms_per_frame(500, 0, 19200000, 100) == 0 &&
                cpu_ms_per_frame(1, 500, 19200000, 0) == 0,
            "no baseline / thread gone / no frames: 0");
    char cpu[64];
    cpu_extra(cpu, sizeof cpu, 81.04, 74, 30.26);
    require(std::strcmp(cpu, " cpu_ms_f=81.0/74.0/30.3") == 0, "cpu extra");
    std::puts("nx_prof_hist_test OK");
    return 0;
}
