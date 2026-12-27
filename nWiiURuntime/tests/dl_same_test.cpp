// yoshiwaits lead 4: runtime/dl_same.h (NWIIU_NX_DL_SAME). Synthetic replays: first call vs repeat of the same
// recording, captured ranges equal or not, nested lists fold into the top-level one, off = nothing counted.
#include "runtime/dl_same.h"

#include <cstdio>
#include <string>

#include "test_support.h"

namespace ds = nwii::runtime::dlsame;

namespace {

struct List {
    ds::ListState st;
    uint64_t rec = 1;  // recording identity (a re-record changes it)
    uint32_t cmds = 10;
};

void replay(ds::Stats& s, List& l, std::initializer_list<std::pair<uint32_t, uint64_t>> ranges) {
    ds::Replay r(s, l.st, l.rec, l.cmds);
    for (const auto& [addr, bytes_hash] : ranges) ds::fold(1, addr, 64, bytes_hash);
}

void test_off_counts_nothing() {
    ds::Stats s;
    s.on = false;
    List l;
    replay(s, l, {{0x100, 7}});
    replay(s, l, {{0x100, 7}});
    test::require(s.calls == 0 && s.same_all == 0, "off: nothing counted");
    test::require(ds::t_acc == nullptr, "off: no accumulator left behind");
    test::require(!ds::g_any.load() && !ds::active(), "off: per-range gate stays closed (no TLS read)");
}

// nxswhd49: active() is true exactly inside an armed replay
void test_active_gate() {
    ds::Stats s;
    s.on = true;
    List l;
    test::require(!ds::active(), "outside a replay");
    {
        ds::Replay r(s, l.st, l.rec, l.cmds);
        test::require(ds::g_any.load() && ds::active(), "inside an armed replay");
    }
    test::require(!ds::active(), "after the replay");
}

void test_first_repeat_same_changed() {
    ds::Stats s;
    s.on = true;
    List l;
    replay(s, l, {{0x100, 7}, {0x200, 9}});  // first call of this recording
    replay(s, l, {{0x100, 7}, {0x200, 9}});  // repeat, same captures
    replay(s, l, {{0x100, 7}, {0x200, 8}});  // repeat, a uniform block changed
    l.rec = 2;                               // re-recorded at the same address
    replay(s, l, {{0x100, 7}, {0x200, 8}});
    test::require(s.calls == 4, "4 top-level replays");
    test::require(s.first == 2, "first call + first after re-record");
    test::require(s.repeat == 2, "two repeats of one recording");
    test::require(s.same_all == 1, "one repeat with equal captures");
    test::require(s.cmds_same_all == 10, "its commands are the memo's potential");
    test::require(s.ranges == 8, "8 captured ranges folded");
}

void test_order_and_address_matter() {
    ds::Stats s;
    s.on = true;
    List l;
    replay(s, l, {{0x100, 7}, {0x200, 9}});
    replay(s, l, {{0x200, 9}, {0x100, 7}});  // same bytes, other order: another command plan
    replay(s, l, {{0x300, 9}, {0x100, 7}});
    test::require(s.same_all == 0, "order / address changes are not 'same'");
}

void test_nested_folds_into_outer() {
    ds::Stats s;
    s.on = true;
    List outer, inner;
    inner.rec = 50;
    for (int i = 0; i < 2; ++i) {
        ds::Replay r(s, outer.st, outer.rec, outer.cmds);
        ds::fold(1, 0x100, 64, 7);
        {
            ds::Replay n(s, inner.st, inner.rec, inner.cmds);
            ds::fold(2, 0x500, 32, 11);
        }
    }
    test::require(s.calls == 2, "nested replays are not counted as top-level calls");
    test::require(s.nested == 2, "nested calls counted apart");
    test::require(s.same_all == 1, "second outer replay (incl. nested capture) is same");
    test::require(s.n_first == 1 && s.n_repeat == 1 && s.n_same == 1, "nested list classified on its own");
    test::require(s.ranges == 4, "top-level ranges include the nested captures");
    test::require(ds::t_acc == nullptr, "stack unwound");
}

// rig 12-26: the outer list is re-recorded every frame, the nested one repeats with equal captures.
void test_nested_repeats_under_rerecorded_outer() {
    ds::Stats s;
    s.on = true;
    List outer, inner;
    inner.rec = 50;
    for (int i = 0; i < 3; ++i) {
        outer.rec = 100 + i;  // new recording each frame
        ds::Replay r(s, outer.st, outer.rec, outer.cmds);
        ds::fold(1, 0x100, 64, 7 + i);  // per-frame uniforms in the outer list
        {
            ds::Replay n(s, inner.st, inner.rec, 3);
            ds::fold(2, 0x500, 32, 11);
        }
    }
    test::require(s.first == 3 && s.repeat == 0, "outer: always first");
    test::require(s.n_repeat == 2 && s.n_same == 2 && s.n_cmds_same == 6, "inner: memo-able repeats seen");
}

void test_line() {
    ds::Stats s;
    s.on = true;
    List l;
    replay(s, l, {{0x100, 7}});
    replay(s, l, {{0x100, 7}});
    const std::string line = ds::take_line(s, 2, 600);
    std::printf("line: %s\n", line.c_str());
    test::require(line.find("dlsame: swap=600 calls/f=1.0 first/f=0.5 repeat/f=0.5 same_all/f=0.5 same%=100.0") == 0,
                  "per frame, same% of repeats");
    test::require(s.calls == 0, "take_line resets the window");
}

}  // namespace

int main() {
    test_off_counts_nothing();
    test_active_gate();
    test_first_repeat_same_changed();
    test_order_and_address_matter();
    test_nested_folds_into_outer();
    test_nested_repeats_under_rerecorded_outer();
    test_line();
    std::printf("dl_same_test: ok\n");
    return 0;
}
