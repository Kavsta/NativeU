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

    // nxswhd49 NWIIU_NX_SLICE_BATCH: same totals, published every kBatchSlices slices or on a guest-thread change
    for (int pass = 0; pass < 2; ++pass) {  // pass 1: through the fast TLS slot (NWIIU_NX_FAST_TLS2)
        if (pass == 1) require(enable_fast_slot() && fast_slot().load() >= 0, "fast slot armed");
        std::atomic<uint64_t> disp{0}, fall{0};
        const uint64_t e0 = g.exits[kImport].load(), p0 = batch_stats().publishes.load();
        g.threads.take();
        for (uint32_t i = 0; i < kBatchSlices - 1; ++i) {
            ++local().exits[kImport];
            flush_slice_batched(disp, fall, 3, 1, 0xE0, 100, 0);
        }
        require(disp.load() == 0 && g.exits[kImport].load() == e0, "nothing published before the batch fills");
        require(local().exits[kImport] == kBatchSlices - 1, "exits stay local inside the batch");
        ++local().exits[kImport];
        flush_slice_batched(disp, fall, 3, 1, 0xE0, 100, 0);  // slice 64: publish
        require(disp.load() == 3 * kBatchSlices && fall.load() == kBatchSlices, "dispatch / fallback totals");
        require(g.exits[kImport].load() == e0 + kBatchSlices, "exit totals");
        require(batch_stats().publishes.load() == p0 + 1, "one publish for 64 slices");
        flush_slice_batched(disp, fall, 1, 0, 0xE0, 10, 2);
        flush_slice_batched(disp, fall, 1, 0, 0xF0, 20, 0);  // thread change publishes 0xE0's pending slice
        require(disp.load() == 3 * kBatchSlices + 1, "thread change publishes the pending slice");
        found = false;
        bool e = false, f = false;
        for (auto& p : g.threads.take()) {
            e |= p.first == 0xE0 && p.second == 100 * kBatchSlices + 10;
            f |= p.first == 0xF0;
        }
        require(e && !f, "instructions keyed by the right guest thread, 0xF0 still pending");
        publish_pending(local());
        for (auto& p : g.threads.take()) found |= p.first == 0xF0 && p.second == 20;
        require(found && disp.load() == 3 * kBatchSlices + 2, "explicit publish drains");
    }
    std::puts("exec_counters_test: ok");
    return 0;
}
