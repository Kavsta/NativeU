#include "runtime/draw_census.h"
#include "test_support.h"

#include <array>

namespace {
using namespace nwii::runtime;
using namespace nwii::runtime::drawcensus;

Gx2State base() {
    Gx2State s;
    s.last_draw = {true, true, 4, 30, 1, 0x1000, 0, 1};
    s.vertex_shader_address = 0x100;
    s.pixel_shader_address = 0x200;
    return s;
}

void test_groups() {
    Gx2State a = base(), b = base();
    test::require(diff_groups(a, b) == 0 && joinable(0), "equal states: no diff");
    b.last_draw.count = 60;
    b.last_draw.indices = 0x2000;
    test::require(diff_groups(a, b) == kArgs && joinable(kArgs), "args only is joinable");
    b = base();
    b.vertex_uniform_blocks[1] = {true, 0x5000, 64};
    test::require(diff_groups(a, b) == kVsBlk && joinable(kVsBlk), "vs block address is joinable");
    b = base();
    b.pixel_shader_address = 0x300;
    test::require(diff_groups(a, b) == kShader && !joinable(kShader), "shader change breaks");
    b = base();
    // register banks are written through Gx2UniformBanks::set (guest memory source)
    GuestMemory memory;
    memory.map(0x10000000, 0x10000, {true, true, false});
    memory.fill(0x10000000, 16, std::array<uint8_t, 1>{0x01}, 0);
    b.uniforms.set(true, memory, 7, 1, 0x10000000, 0);
    test::require((diff_groups(a, b) & kVsReg) && !joinable(diff_groups(a, b)), "vs registers break");
    b = base();
    b.uniforms.set(false, memory, 3, 1, 0x10000000, 0);
    test::require(diff_groups(a, b) == kPsBlk && !joinable(kPsBlk), "ps registers break");
    b = base();
    b.uniforms.set(true, memory, 0, 0, 0x10000000, 0);  // empty write: valid bank, same words
    test::require(diff_groups(a, b) == kVsReg, "a newly valid vs bank breaks the run");
    b = base();
    b.last_draw.mode = 5;
    test::require(diff_groups(a, b) == kMode, "mode change is its own group");
    b = base();
    b.pixel_texture_addresses[2] = 9;
    test::require(diff_groups(a, b) == kTex, "texture group");
}

void test_runs() {
    Census c;
    Gx2State s = base();
    c.on_event(Gx2Event::draw, s);
    s.last_draw.count = 6;  // join_args
    c.on_event(Gx2Event::draw, s);
    s.vertex_uniform_blocks[0] = {true, 0x10, 16};  // join_blk
    c.on_event(Gx2Event::draw, s);
    s.pixel_shader_address = 0x999;  // break: shader
    c.on_event(Gx2Event::draw, s);
    c.on_event(Gx2Event::clear_color, s);  // non-draw event closes the run
    c.on_event(Gx2Event::draw, s);
    const Stats st = c.take();
    test::require(st.draws == 5 && st.pairs == 3, "draw and pair counts");
    test::require(st.join_args == 1 && st.join_blk == 1 && st.not_joinable == 1, "pair classes");
    test::require(st.sole_blocker[5] == 1 && st.changed[5] == 1, "shader is the sole blocker once");
    test::require(st.break_op == 1, "a non-draw event is counted");
    test::require(st.draws_in_runs == 3 && st.run_hist[0] == 2 && st.run_hist[2] == 1,
                  "one run of 3 draws, two singles");
    test::require(Census::format(st, 150).find("DRAW-CENSUS swap=150 draws=5") == 0, "line prefix");
    test::require(c.take().draws == 0, "take resets");
}
}  // namespace

int main() {
    test_groups();
    test_runs();
    return 0;
}
