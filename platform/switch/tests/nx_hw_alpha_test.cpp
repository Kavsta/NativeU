// nxhwalpha: NWIIU_NX_HW_ALPHA (nx/hw_alpha.h) against a fake GPU that records the deko3d calls. Synthetic data only.
#undef NDEBUG
#include "nx/hw_alpha.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

static int g_fail = 0;
static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        ++g_fail;
    }
}

using namespace nwii::nx::hwalpha;

struct FakeGpu {
    std::vector<std::string> calls;
    uint32_t op = kAlways;
    float ref = -1.0f;
    void bind_color(uint32_t o) {
        op = o;
        calls.push_back("color " + std::to_string(o));
    }
    void set_ref(float r) {
        ref = r;
        calls.push_back("ref " + std::to_string(r));
    }
};

// A fragment uniform block (std140) with `at` at byte `off`.
static std::vector<uint8_t> block(uint32_t off, float x, float y, uint32_t size = 0) {
    std::vector<uint8_t> b(size ? size : off + 16, 0);
    const float at[4] = {x, y, 0.0f, 0.0f};
    std::memcpy(b.data() + off, at, 8);
    return b;
}

int main() {
    // word
    require(parse(nullptr) == Mode::off, "unset = off");
    require(parse("") == Mode::off, "empty = off");
    require(parse("0") == Mode::off, "0 = off");
    require(parse("2") == Mode::off, "2 = off");
    require(parse("1") == Mode::on, "1 = on");
    require(parse("verify") == Mode::verify, "verify");

    // compare op = at.x as the GLSL block reads it
    require(compare_op(0.0f) == kAlways, "at.x 0 = test off = Always");
    require(compare_op(0.5f) == kAlways, "at.x 0.5 = off (the block tests > 0.5)");
    require(compare_op(std::numeric_limits<float>::quiet_NaN()) == kAlways, "NaN = off");
    require(compare_op(1.0f) == kNever, "func 0 never = DkCompareOp_Never (1)");
    require(compare_op(5.0f) == 5, "func 4 greater = DkCompareOp_Greater (5)");
    require(compare_op(8.0f) == kAlways, "func 7 always = 8");
    require(compare_op(4.6f) == 5, "rounds like int(at.x + 0.5)");
    require(compare_op(9.0f) == kNever, "f = 8 passes nothing in the block = Never");
    require(compare_op(1e30f) == kNever, "huge = Never");

    // table
    {
        Table t;
        const size_t n = t.parse("# alpha_hw 1\n0123456789abcdef\t4192\t0\nFEDCBA9876543210\t4176\t1\r\nbad line\n"
                                 "0123456789abcde\t16\t0\n1111111111111111\t4193\t0\n");
        require(n == 2, "two good rows");
        require(t.bad() == 3, "three bad rows (no hash, short hash, offset not vec4-aligned)");
        const Entry* e = t.find(0x0123456789abcdefull);
        require(e && e->offset == 4192 && !e->native_kill, "row 1");
        const Entry* k = t.find(0xfedcba9876543210ull);
        require(k && k->offset == 4176 && k->native_kill, "row 2 (CRLF, native kill)");
        require(t.find(0x1111111111111111ull) == nullptr, "rejected row absent");
    }

    // boot decision
    require(boot(Mode::off, false) == Boot::off, "no word, no record");
    require(boot(Mode::on, true) == Boot::use, "word + record");
    require(boot(Mode::verify, true) == Boot::use, "verify + record");
    require(boot(Mode::on, false) == Boot::ignore_word, "word without record: change nothing");
    require(boot(Mode::off, true) == Boot::refuse_pack, "record without word: refuse the pack");

    const Entry e{4192, false};
    // at = (5, 0.5): Greater, ref 0.5
    {
        Tracker t;
        Counters c;
        FakeGpu g;
        const auto b = block(4192, 5.0f, 0.5f);
        t.on_pipeline_bound();
        before_draw(t, &c, &e, b.data(), uint32_t(b.size()), g);
        require(g.op == 5, "at.x 5 -> alphaCompareOp Greater");
        require(g.ref == 0.5f, "ref 0.5");
        require(g.calls.size() == 2, "one colour bind + one ref");
        // same state again: nothing
        before_draw(t, &c, &e, b.data(), uint32_t(b.size()), g);
        require(g.calls.size() == 2, "two draws with the same state emit one bind");
        require(c.color_binds == 1 && c.ref_sets == 1 && c.draws_by_op[5] == 2, "counters");
        require(c.at_reads == 1, "the second draw reuses the memo (same push, same offset)");
        // new pipeline: its colour state has the test off -> bind again, ref unchanged -> no ref call
        t.on_pipeline_bound();
        before_draw(t, &c, &e, b.data(), uint32_t(b.size()), g);
        require(g.calls.size() == 3 && g.calls.back() == "color 5", "pipeline change rebinds the func only");
        // ref change only
        const auto b2 = block(4192, 5.0f, 0.25f);
        t.on_uniform_moved();
        before_draw(t, &c, &e, b2.data(), uint32_t(b2.size()), g);
        require(g.calls.size() == 4 && g.ref == 0.25f, "ref change: one ref call, no colour bind");
    }
    // at.x = 0: Always, and nothing emitted on a fresh pipeline
    {
        Tracker t;
        FakeGpu g;
        const auto b = block(4192, 0.0f, 0.7f);
        t.on_pipeline_bound();
        before_draw(t, nullptr, &e, b.data(), uint32_t(b.size()), g);
        require(g.calls.empty(), "alpha off on a fresh pipeline: no call (already Always)");
        // after a Greater draw, an off draw binds Always back
        const auto on = block(4192, 5.0f, 0.5f);
        t.on_uniform_moved();
        before_draw(t, nullptr, &e, on.data(), uint32_t(on.size()), g);
        t.on_uniform_moved();
        before_draw(t, nullptr, &e, b.data(), uint32_t(b.size()), g);
        require(g.op == kAlways && g.calls.back() == "color 8", "at.x 0 -> Always");
    }
    // shader not in the table: hardware test stays off even with at on
    {
        Tracker t;
        Counters c;
        FakeGpu g;
        const auto b = block(4192, 5.0f, 0.5f);
        before_draw(t, &c, nullptr, b.data(), uint32_t(b.size()), g);
        require(g.calls.empty(), "shader keeps its own alpha block: no hardware test");
        require(c.draws_by_op[0] == 1, "counted as not in table");
    }
    // `at` beyond the bound size reads as zero (trimmed push) = off
    {
        Tracker t;
        FakeGpu g;
        const auto b = block(4192, 5.0f, 0.5f);
        before_draw(t, nullptr, &e, b.data(), 4192, g);
        require(g.calls.empty(), "at past the bound range = 0 = off");
    }
    // native kill counter (verify)
    {
        Tracker t;
        Counters c;
        FakeGpu g;
        const Entry k{4192, true};
        const auto b = block(4192, 7.0f, 0.1f);
        before_draw(t, &c, &k, b.data(), uint32_t(b.size()), g);
        require(c.native == 1, "hwalpha_native counts alpha-on draws whose shader keeps a kill");
        const auto off = block(4192, 0.0f, 0.1f);
        t.on_uniform_moved();
        before_draw(t, &c, &k, off.data(), uint32_t(off.size()), g);
        require(c.native == 1, "alpha-off draw is not counted");
    }
    // Never needs no ref
    {
        Tracker t;
        FakeGpu g;
        const auto b = block(4192, 1.0f, 0.3f);
        before_draw(t, nullptr, &e, b.data(), uint32_t(b.size()), g);
        require(g.calls.size() == 1 && g.op == kNever, "Never: colour bind only");
    }
    // reset (new command buffer) forgets the ref
    {
        Tracker t;
        FakeGpu g;
        const auto b = block(4192, 5.0f, 0.5f);
        before_draw(t, nullptr, &e, b.data(), uint32_t(b.size()), g);
        t.reset();
        before_draw(t, nullptr, &e, b.data(), uint32_t(b.size()), g);
        require(g.calls.size() == 4, "new command buffer: func and ref set again");
    }
    if (g_fail) {
        std::fprintf(stderr, "nx_hw_alpha_test: %d failures\n", g_fail);
        return 1;
    }
    std::puts("nx_hw_alpha_test OK");
    return 0;
}
