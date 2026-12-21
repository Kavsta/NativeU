// wiimetal: dropped draws (runtime/draw_skip.h). NWIIU_PIPELINE_RETRY pauses and
// bookkeeping, the NWIIU_PIPELINE_FAIL_TEST counter, and what a dropped draw's
// depth clear does in the stream planner (NWIIU_SKIP_KEEPS_CLEAR). Synthetic
// keys and handles only.
#include "runtime/draw_skip.h"
#include "runtime/gpu_stream.h"
#include "test_support.h"

#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace {
using namespace nwii::runtime;
using namespace nwii::runtime::stream;
using Key = std::tuple<uint32_t, uint64_t>;

Handle H(uintptr_t n) { return reinterpret_cast<Handle>(n); }

void test_pause_grows_to_a_cap() {
    using drawskip::retry_pause_ms;
    test::require(retry_pause_ms(0) == 0, "no failure, no pause");
    test::require(retry_pause_ms(1) == 250 && retry_pause_ms(2) == 500 &&
                      retry_pause_ms(3) == 1000,
                  "the pause doubles per failure in a row");
    test::require(retry_pause_ms(8) == 30000 && retry_pause_ms(1000) == 30000 &&
                      retry_pause_ms(UINT32_MAX) == 30000,
                  "the pause stops at 30 s (no shift overflow)");
    for (uint32_t n = 1; n < 40; ++n) {
        test::require(retry_pause_ms(n + 1) >= retry_pause_ms(n), "the pause never shrinks");
    }
}

void test_failed_key_waits_then_tries() {
    drawskip::PipelineRetry<Key> r;
    const Key a{1, 2}, b{1, 3};
    test::require(r.may_try(a, 0) && r.size() == 0, "an unknown key may build");
    test::require(r.note_fail(a, 1000) == 250, "first failure: 250 ms");
    test::require(!r.may_try(a, 1000) && !r.may_try(a, 1249), "not before the pause is over");
    test::require(r.may_try(a, 1250), "after the pause it is tried again");
    test::require(r.may_try(b, 1000), "another key is not held up");
    test::require(r.note_fail(a, 1250) == 500 && !r.may_try(a, 1749) && r.may_try(a, 1750),
                  "a second failure waits longer");
    test::require(r.size() == 1, "one failed key");
}

void test_success_forgets_the_failures() {
    drawskip::PipelineRetry<Key> r;
    const Key a{7, 7};
    test::require(r.note_ok(a) == 0, "never failed");
    r.note_fail(a, 0);
    r.note_fail(a, 300);
    test::require(r.note_ok(a) == 2, "how many tries failed before");
    test::require(r.size() == 0 && r.may_try(a, 301), "the key is clean again");
    test::require(r.note_fail(a, 400) == 250, "and starts at the first pause");
}

void test_threads() {
    drawskip::PipelineRetry<Key> r;
    std::vector<std::thread> pool;
    for (uint32_t t = 0; t < 4; ++t) {
        pool.emplace_back([&r, t] {
            for (uint32_t i = 0; i < 500; ++i) {
                const Key k{t, i % 8};
                r.note_fail(k, i);
                r.may_try(k, i);
                if (i % 3 == 0) r.note_ok(k);
            }
        });
    }
    for (auto& t : pool) t.join();
    test::require(r.size() <= 32, "only the keys that were used");
}

void test_fail_test_counter() {
    drawskip::FailTest off(0), third(3), all(1);
    std::string seen;
    for (int i = 0; i < 7; ++i) {
        test::require(!off.hit(), "0 = never");
        test::require(all.hit(), "1 = always");
        seen += third.hit() ? 'x' : '.';
    }
    test::require(seen == "..x..x.", "every third build");
}

// The frame: clear depth, draw A (dropped), draw B on the same attachments.
DrawRec draw(const DepthClear& clear) {
    DrawRec d;
    d.pipeline = H(1);
    d.colors[0] = H(1);
    d.color_count = 1;
    d.depth = H(10);
    d.depth_clear = clear;
    return d;
}

void test_dropped_draw_keeps_its_clear() {
    const DepthClear clear{true, true, 1.0f, 3};
    // reference: A is drawn and carries the clear
    Stream full;
    full.add_draw(draw(clear));
    full.add_draw(draw({}));
    const auto want = build_plan(full);
    // A dropped without keeping the clear: B loads the previous frame's depth
    Stream lost;
    lost.add_draw(draw({}));
    const auto bad = build_plan(lost);
    test::require(!bad[0].depth_clear.pending(), "without the switch the clear is gone");
    // A dropped, its clear recorded
    Stream kept;
    kept.add_clear_depth(H(10), clear);
    kept.add_draw(draw({}));
    PlanStats st;
    const auto got = build_plan(kept, &st);
    test::require(got[0].kind == StepKind::begin_pass && got[0].depth_clear == want[0].depth_clear,
                  "the next pass on that depth buffer clears it as the dropped draw would have");
    test::require(st.passes == 1 && st.standalone_clears == 0 && st.folded_clears == 1,
                  "no extra pass");
}

void test_every_draw_dropped_still_clears() {
    Stream s;
    s.add_clear_depth(H(10), {true, false, 0.0f, 0});
    PlanStats st;
    const auto plan = build_plan(s, &st);
    test::require(plan.size() == 1 && plan[0].kind == StepKind::clear_depth_pass &&
                      plan[0].target == H(10) && plan[0].depth_clear.depth,
                  "with no draw left the clear is its own pass");
}

}  // namespace

int main() {
    test_pause_grows_to_a_cap();
    test_failed_key_waits_then_tries();
    test_success_forgets_the_failures();
    test_threads();
    test_fail_test_counter();
    test_dropped_draw_keeps_its_clear();
    test_every_draw_dropped_still_clears();
    std::puts("draw_skip_test ok");
    return 0;
}
