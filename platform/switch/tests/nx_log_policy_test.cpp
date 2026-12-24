// nxproxy: log() flush policy (synthetic ticks).
#undef NDEBUG
#include "nx/log_policy.h"

#include <cstdio>
#include <cstdlib>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using namespace nwii::nx::logpolicy;
    require(!force_line(nullptr) && !force_line("") && !force_line("1") && force_line("line"), "force_line spellings");
    const uint64_t hz = 19'200'000;  // Switch system tick
    uint64_t last = 0;
    // boot (no sync thread): every line flushed, fsync at most once a second
    Action a = on_line(false, false, hz, last, hz);
    require(a.flush && a.fsync && last == hz, "first line after 1 s: flush + fsync");
    a = on_line(false, false, hz + hz / 2, last, hz);
    require(a.flush && !a.fsync && last == hz, "0.5 s later: flush only");
    a = on_line(false, false, 2 * hz, last, hz);
    require(a.flush && a.fsync && last == 2 * hz, "1 s later: fsync again");
    // sync thread running: log() never touches the card
    for (uint64_t t = 2 * hz; t < 10 * hz; t += hz / 3) {
        a = on_line(true, false, t, last, hz);
        require(!a.flush && !a.fsync, "buffered while the sync thread runs");
    }
    require(last == 2 * hz, "buffered lines leave last_sync alone");
    // NWIIU_NX_LOG_FLUSH=line: old rule even with the sync thread
    a = on_line(true, true, 10 * hz, last, hz);
    require(a.flush && a.fsync, "forced line flush");
    a = on_line(true, true, 10 * hz + 1, last, hz);
    require(a.flush && !a.fsync, "forced: fsync rate limited");
    // boot marks
    BootAction b = on_boot_mark(false, false, "beat instr=1 swaps=2");
    require(!b.keep_open && b.commit, "boot: open/commit/close per mark");
    b = on_boot_mark(true, false, "beat instr=1 swaps=2");
    require(b.keep_open && !b.commit, "sync thread: beat buffered");
    b = on_boot_mark(true, false, "swap 600 presented (now 600)");
    require(b.keep_open && !b.commit, "sync thread: swap mark buffered");
    require(on_boot_mark(true, false, "main: NXDONE exit=0").commit, "NXDONE commits inline");
    require(on_boot_mark(true, false, "title: ERROR x").commit, "ERROR commits inline");
    require(on_boot_mark(true, false, "WATCHDOG stall 3046 ms").commit, "watchdog stall commits inline");
    require(!on_boot_mark(true, false, "WATCHDOG recovered presents=1").commit, "recovered is buffered");
    require(on_boot_mark(true, false, nullptr).commit, "null stage commits");
    b = on_boot_mark(true, true, "beat");
    require(!b.keep_open && b.commit, "NWIIU_NX_LOG_FLUSH=line keeps the old rule");
    std::puts("nx_log_policy_test OK");
    return 0;
}
