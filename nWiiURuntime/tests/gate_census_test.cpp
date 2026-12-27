// fable-L4 (2026-12-23): census v2 tables of runtime/gate_cost.h (NWIIU_NX_LOCK_CENSUS): hold time per
// (guest thread, import) and the wider holder-sample table. Header only; the line format is covered by
// gx2_gate_test (it needs the runtime).
#undef NDEBUG
#include "runtime/gate_cost.h"

#include <cstdio>
#include <string>

namespace gc = nwii::runtime::gatecost;

namespace {
int g_failures = 0;
void require(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

void test_hold_table() {
    gc::HoldTable t;
    gc::HoldEntry top[4]{};
    require(t.top(top, 4) == 0 && t.total_ns() == 0, "hold table: empty");
    t.add(0x01000000, 0xC0005450, 300);
    t.add(0x01000000, 0xC0005450, 200);
    t.add(0x18881B30, 0xC0005518, 900);
    t.add(0, 0, 50);  // the scheduler itself: no guest thread, no import
    t.add(0x18881B30, 0, 70);
    const size_t n = t.top(top, 4);
    require(n == 4 && top[0].thread == 0x18881B30 && top[0].pc == 0xC0005518 && top[0].ns == 900 && top[0].n == 1,
            "hold table: top entry by time");
    require(top[1].thread == 0x01000000 && top[1].ns == 500 && top[1].n == 2, "hold table: same key accumulates");
    require(top[2].ns == 70 && top[2].pc == 0 && top[3].ns == 50 && top[3].thread == 0,
            "hold table: scheduler entries are keyed per thread");
    require(t.total_ns() == 1520, "hold table: total");
    gc::HoldEntry two[2]{};
    require(t.top(two, 2) == 2 && two[0].ns == 900 && two[1].ns == 500, "hold table: top k smaller than the table");
    t.clear();
    require(t.top(top, 4) == 0 && t.total_ns() == 0, "hold table: clear");
}

// More distinct keys than slots: nothing is lost, the excess is summed in the overflow bucket (FFFFFFFF).
void test_hold_overflow() {
    gc::HoldTable t;
    const uint32_t keys = 4 * static_cast<uint32_t>(gc::kHoldSlots);
    uint64_t sum = 0;
    for (uint32_t round = 0; round < 3; ++round)
        for (uint32_t i = 0; i < keys; ++i) {
            t.add(0x10000000 + (i % 7) * 0x1000, 0xC0000000 + i * 8, 10 + i);
            sum += 10 + i;
        }
    require(t.total_ns() == sum, "hold overflow: every nanosecond is counted once");
    require(t.overflow.n != 0 && t.overflow.thread == 0xFFFFFFFFu, "hold overflow: excess keys in the overflow bucket");
    uint64_t listed = 0, entries = 0;
    bool all_rounds = true;
    for (const auto& e : t.slots) {
        listed += e.ns;
        entries += e.n != 0;
        all_rounds &= e.n == 0 || e.n == 3;
    }
    require(all_rounds, "hold overflow: a stored key saw all three rounds (keys never move)");
    require(entries > gc::kHoldSlots / 2, "hold overflow: the table fills well before it overflows");
    require(listed + t.overflow.ns == sum, "hold overflow: slots + overflow = total");
    gc::HoldEntry top[1]{};
    require(t.top(top, 1) == 1 && top[0].thread == 0xFFFFFFFFu, "hold overflow: the bucket competes in the top list");
}

// hw40: two extra guest threads made GX2 calls and (thread, import) pairs passed the old 48 slots, so 20 % of the
// holder samples were printed as FFFFFFFF. 3 threads x 50 imports must fit now.
void test_holder_slots() {
    std::array<gc::HolderCount, gc::kHolderSlots> t{};
    for (uint32_t thread = 1; thread <= 3; ++thread)
        for (uint32_t pc = 0; pc < 50; ++pc) gc::add_holder(t, thread, 0xC0000000 + pc * 8);
    gc::add_holder(t, 2, 0xC0000000 + 7 * 8);
    gc::HolderCount top[gc::kHolderTop]{};
    const size_t n = gc::top_holders(t, top, gc::kHolderTop);
    bool overflow = false;
    for (const auto& e : t) overflow |= e.thread == 0xFFFFFFFFu;
    require(n == gc::kHolderTop && !overflow, "holders: 150 (thread, import) pairs without the overflow bucket");
    require(top[0].thread == 2 && top[0].pc == 0xC0000000 + 7 * 8 && top[0].n == 2, "holders: top entry");
}
}  // namespace

int main() {
    test_hold_table();
    test_hold_overflow();
    test_holder_slots();
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
