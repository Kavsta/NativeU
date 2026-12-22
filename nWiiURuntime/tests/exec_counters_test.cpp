// nxcount: executor arrival classification, per-thread instruction table, slice flush.
#undef NDEBUG
#include "runtime/exec_counters.h"

#include <cstdio>
#include <cstdlib>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using namespace nwii::runtime::execcount;
    require(classify_arrival(0x100, 0x100, 0x200) == kBlr, "pc == lr is a blr return");
    require(classify_arrival(0x200, 0x100, 0x200) == kBctr, "pc == ctr is bctr");
    require(classify_arrival(0x300, 0x100, 0x200) == kDirect, "else direct");
    require(classify_arrival(0x100, 0x100, 0x100) == kBlr, "lr wins a tie");

    ThreadInstr t;
    t.add(0xA0, 100); t.add(0xB0, 300); t.add(0xA0, 50); t.add(0xC0, 0);
    auto v = t.take();
    require(v.size() == 2, "zero adds create no slot");
    require(v[0].first == 0xB0 && v[0].second == 300 && v[1].first == 0xA0 && v[1].second == 150, "sorted totals");
    require(t.take().empty(), "take resets");
    t.add(0, 11);
    t.add(0xF0, 7);
    auto named = t.take();
    require(named.size() == 2 && named[0].first == 0 && named[0].second == 11 &&
            named[1].first == 0xF0 && named[1].second == 7, "anonymous count isolated");
    // Overflow never inflates the last named thread.
    uint64_t total = 0;
    for (uint32_t i = 1; i <= ThreadInstr::kSlots + 10; ++i) { t.add(i, 7); total += 7; }
    uint64_t got = 0;
    auto bins = t.take();
    require(bins.front().first == UINT32_MAX && bins.front().second > 7, "overflow has a separate label");
    for (auto& p : bins) got += p.second;
    require(got == total, "overflow threads fold, total preserved");

    // flush_slice publishes and clears the thread-local counts
    Global& g = global();
    const uint64_t b0 = g.exits[kBlr].load(), i0 = g.interp_steps.load();
    local().exits[kBlr] += 5; local().exits[kNoFit] += 2;
    flush_slice(0xD0, 1234, 9);
    require(g.exits[kBlr].load() == b0 + 5, "blr published");
    require(local().exits[kBlr] == 0 && local().exits[kNoFit] == 0, "local cleared");
    require(g.interp_steps.load() == i0 + 9, "interp steps published");
    bool found = false;
    for (auto& p : g.threads.take()) found |= p.first == 0xD0 && p.second == 1234;
    require(found, "thread instructions published");
    return 0;
}
