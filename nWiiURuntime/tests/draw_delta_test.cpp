// nxdelta step 0 (draw_delta.h): group lists cover Gx2State exactly; diff / apply rebuild the full state from
// dirty groups only (operator== and the gx2_state_regions byte key) over random streams with resets; unit skip
// needs address AND bytes; counters and the go rule; negative controls that must fail.
#include "runtime/draw_delta.h"
#include "runtime/gx2_state_regions.h"
#include "test_support.h"

#include <algorithm>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace nwii::runtime;
using namespace nwii::runtime::drawdelta;

namespace {

void test_lists_cover_state() {
    std::multiset<std::string> regions;
#define NWII_N(m) regions.insert(#m);
    NWII_GX2_STATE_W(NWII_N)
    NWII_GX2_STATE_W_DRAW(NWII_N)
    NWII_GX2_STATE_P(NWII_N)
    NWII_GX2_STATE_V(NWII_N)
#undef NWII_N
    std::multiset<std::string> mine(std::begin(kMemberNames), std::end(kMemberNames));
    for (const auto& n : mine)
        test::require(mine.count(n) == 1, ("member in one group only: " + n).c_str());
    test::require(mine == regions, "delta groups list every Gx2State member of the region lists");
    uint64_t bytes = 0;
    for (const auto b : kGroupBytes) bytes += b;
    test::require(bytes <= sizeof(Gx2State) && bytes * 10 >= sizeof(Gx2State) * 9, "group bytes ~ sizeof(Gx2State)");
}

struct Mem {
    std::map<uint32_t, std::array<uint8_t, 0x9C>> bytes;
    bool read(uint32_t a, uint32_t size, uint8_t* out) {
        auto& b = bytes[a];
        std::memcpy(out, b.data(), size);
        return true;
    }
};

// Change one member of group g (returns false if the change happened to be a no-op).
bool mutate(Gx2State& s, uint32_t g, std::mt19937& rng, GuestMemory& memory) {
    const Gx2State before = s;
    const uint32_t r = rng();
    switch (g) {
    case kShaders: (r & 1 ? s.pixel_shader_address : s.vertex_shader_address) = 0x1000 + (r % 7) * 0x100; break;
    case kVtex: s.vertex_texture_addresses[r % 32] = (r >> 8) % 3 ? 0x2000 + (r % 5) * 0x100 : 0; break;
    case kPtex: s.pixel_texture_addresses[r % 32] = (r >> 8) % 3 ? 0x3000 + (r % 5) * 0x100 : 0; break;
    case kTexCopy: {
        Gx2DescriptorCopy c;
        c.address = 0x3000 + (r % 5) * 0x100;
        c.size = 0x9C;
        c.bytes[r % 0x9C] = static_cast<uint8_t>(r >> 8);
        s.pixel_bindings.set(r % 4, c);
        break;
    }
    case kSamplers: s.pixel_sampler_addresses[r % 18] = (r >> 8) % 3 ? 0x4000 + (r % 4) * 0x10 : 0; break;
    case kVBlocks: s.vertex_uniform_blocks[r % 16] = {true, 0x5000 + (r % 9) * 0x100, 0x40}; break;
    case kPBlocks: s.pixel_uniform_blocks[r % 16] = {true, 0x6000 + (r % 9) * 0x100, 0x40}; break;
    case kAttribs: s.attribute_buffers[r % 16] = {true, 0x7000 + (r % 9) * 0x100, 0x80, 16}; break;
    case kTargets: s.color_buffers[r % 8].args[0] = 0x8000 + (r % 4) * 0x100; break;
    case kRaster: s.viewport.args[r % 6] = r >> 4; break;
    case kDraw: s.last_draw.count = r % 300; break;
    case kRegs: {
        memory.fill(0x10000000, 16, std::array<uint8_t, 1>{static_cast<uint8_t>(r)}, 0);
        s.uniforms.set(r & 1, memory, (r >> 4) % 64, 1, 0x10000000, 0);
        break;
    }
    case kSetup: s.tv_scale.args[r % 2] = r; break;
    case kInval: ++s.invalidate_seq; break;
    case kCounters: ++s.draw_count; break;
    }
    return !(before == s) || g == kCounters;  // display_lists never compare; draw_count always moves
}

// Random stream: every draw flips a random set of groups; non-draw events and invalidates in between.
void test_random_streams(bool verify) {
    GuestMemory memory;
    memory.map(0x10000000, 0x10000, {true, true, false});
    std::mt19937 rng(verify ? 7 : 11);
    Mem mem;
    for (uint32_t a = 0x2000; a < 0x4100; a += 0x10) mem.bytes[a].fill(static_cast<uint8_t>(a >> 4));
    Profile p(verify ? Mode::verify : Mode::profile);
    Gx2State s;
    uint64_t draws = 0, others = 0;
    for (int i = 0; i < 20000; ++i) {
        const uint32_t r = rng() % 100;
        if (r < 4) {
            p.other();
            ++others;
            continue;
        }
        const uint32_t flips = rng() % 4;
        for (uint32_t k = 0; k < flips; ++k) mutate(s, rng() % kGroups, rng, memory);
        if (rng() % 50 == 0) mem.bytes[0x2000 + (rng() % 5) * 0x100][rng() % 0x9C] ^= 0x5A;  // rewrite a descriptor
        p.draw(s, [&](uint32_t a, uint32_t n, uint8_t* out) { return mem.read(a, n, out); });
        ++draws;
    }
    const auto st = p.take();
    test::require(st.draws == draws && st.others == others, "draws / others counted");
    test::require(st.bad == 0, "rebuilt state equals the full copy on every draw");
    test::require(!verify || st.checked == draws, "verify checks every draw");
    test::require(st.clean_groups + st.dirty_groups == draws * kGroups, "every group clean or dirty per draw");
    test::require(st.tex_skip <= st.tex_same_addr && st.tex_same_addr <= st.tex_bound, "skip <= same address <= bound");
    test::require(st.resets >= others / 2 && st.inval_resets > 0, "resets after other commands and invalidates");
}

// diff + apply over a stream rebuilds the state byte for byte (W-region key) and equal by value.
void test_rebuild_bytes() {
    GuestMemory memory;
    memory.map(0x10000000, 0x10000, {true, true, false});
    std::mt19937 rng(3);
    Gx2State full, rebuilt;
    std::vector<uint8_t> sa, sb;
    for (int i = 0; i < 5000; ++i) {
        Mask want = 0, tried = 0;  // distinct groups: two edits of one group could cancel out
        for (uint32_t k = 0; k < 3; ++k) {
            const uint32_t g = rng() % kGroups;
            if (tried & (Mask{1} << g)) continue;
            tried |= Mask{1} << g;
            if (mutate(full, g, rng, memory)) want |= Mask{1} << g;
        }
        const Mask m = diff(rebuilt, full);
        test::require((m & want & ~(Mask{1} << kCounters)) == (want & ~(Mask{1} << kCounters)),
                      "every changed group is dirty");
        test::require((m & ~want) == 0, "no group dirty that did not change");
        apply(rebuilt, full, m);
        test::require(rebuilt == full, "rebuilt == full copy");
        test::require(stateregions::state_key(rebuilt, sa) == stateregions::state_key(full, sb),
                      "rebuilt bytes == full copy bytes (W region)");
    }
}

// Each group alone flips exactly its bit.
void test_single_groups() {
    GuestMemory memory;
    memory.map(0x10000000, 0x10000, {true, true, false});
    std::mt19937 rng(5);
    for (uint32_t g = 0; g < kGroups; ++g) {
        Gx2State a;
        Gx2State b = a;
        int tries = 0;
        while (!mutate(b, g, rng, memory) && ++tries < 20) {}
        test::require(diff(a, b) == (Mask{1} << g), (std::string("only group ") + kGroupNames[g]).c_str());
    }
}

void test_units_and_counters() {
    Mem mem;
    mem.bytes[0x2000].fill(1);
    mem.bytes[0x4000].fill(2);
    Profile p(Mode::verify);
    Gx2State s;
    s.vertex_shader_address = 0x100;
    s.pixel_shader_address = 0x200;
    s.pixel_texture_addresses[0] = 0x2000;
    s.pixel_sampler_addresses[0] = 0x4000;
    const auto rd = [&](uint32_t a, uint32_t n, uint8_t* out) { return mem.read(a, n, out); };
    p.draw(s, rd);  // first: reset
    p.draw(s, rd);  // same everything
    mem.bytes[0x2000][5] = 9;  // descriptor rewritten at the same address
    p.draw(s, rd);
    p.other();  // a clear
    p.draw(s, rd);  // reset again
    s.pixel_uniform_blocks[2] = {true, 0x5000, 64};
    p.draw(s, rd);  // one block
    s.pixel_uniform_blocks[2] = {true, 0x5100, 64};
    p.draw(s, rd);  // one block again: run of 3
    s.pixel_shader_address = 0x300;
    p.draw(s, rd);  // shader changes
    const auto st = p.take();
    test::require(st.draws == 7 && st.resets == 2 && st.others == 1, "draws / resets");
    test::require(st.tex_bound == 7 && st.tex_same_addr == 5, "tex bound / same address");
    test::require(st.tex_skip == 4, "a rewritten descriptor is not a skip; resets are not skips");
    test::require(st.samp_skip == 5, "sampler skips");
    test::require(st.shader_same == 4, "shader triple same on 4 of 7 draws");
    test::require(st.one_block == 2 && st.run_max == 3 && st.runs == 1, "one-block run");
    test::require(st.dirty[kShaders] == 3, "shader group dirty on 2 resets + 1 change");
    test::require(st.bad == 0 && st.checked == 7, "verify clean");
    test::require(Profile::go(st), "tex_skip 4/7 and shader 4/7 are both >= 50 %: go");
    const std::string line = Profile::format(st, 300, 1.0, true);
    test::require(line.rfind("delta: swap=300 mode=verify draws/f=7.0 ", 0) == 0, "line head");
    test::require(line.find(" bad=0 | dirty%: shader=") != std::string::npos, "line tail");
    std::printf("%s\n", line.c_str());

    Profile::Stats g{};
    g.draws = 10, g.tex_bound = 10, g.tex_skip = 5, g.shader_same = 5;
    test::require(Profile::go(g), "go at exactly 50 / 50");
    g.tex_skip = 4;
    test::require(!Profile::go(g), "no go below 50 % texture skips");
}

// Negative controls: each must make the check fail.
void test_negative_controls() {
    GuestMemory memory;
    memory.map(0x10000000, 0x10000, {true, true, false});
    Mem mem;
    const auto rd = [&](uint32_t a, uint32_t n, uint8_t* out) { return mem.read(a, n, out); };
    // 1. a group left out of the diff: verify must count bad (for every group but the never-compared ones)
    std::mt19937 rng(9);
    for (uint32_t g = 0; g < kGroups; ++g) {
        if (g == kInval) continue;  // an invalidate is a reset (full copy), never a delta
        Profile p(Mode::verify);
        p.skip_diff_for_test_ = Mask{1} << g;
        Gx2State s;
        p.draw(s, rd);
        int tries = 0;
        while (!mutate(s, g, rng, memory) && ++tries < 20) {}
        if (g == kCounters) ++s.draw_count;
        p.draw(s, rd);
        test::require(p.take().bad == 1, (std::string("control: missing group caught: ") + kGroupNames[g]).c_str());
    }
    // 2. skip on address alone counts a rewritten descriptor as clean (the bytes check must not be skipped)
    mem.bytes[0x2000].fill(1);
    for (const bool addr_only : {false, true}) {
        Profile p(Mode::profile);
        p.addr_only_for_test_ = addr_only;
        Gx2State s;
        s.pixel_texture_addresses[0] = 0x2000;
        p.draw(s, rd);
        mem.bytes[0x2000][0] ^= 0xFF;
        p.draw(s, rd);
        test::require(p.take().tex_skip == (addr_only ? 1u : 0u), "control: address-only skip is wrong");
    }
    // 3. no reset after a non-draw command: the next draw would compare against the old one
    Profile p(Mode::profile);
    Gx2State s;
    s.pixel_texture_addresses[0] = 0x2000;
    p.draw(s, rd);
    p.other();
    p.draw(s, rd);
    test::require(p.take().tex_skip == 0, "a draw after a surface op / clear / swap is never a skip");
}

}  // namespace

int main() {
    test_lists_cover_state();
    test_single_groups();
    test_rebuild_bytes();
    test_random_streams(false);
    test_random_streams(true);
    test_units_and_counters();
    test_negative_controls();
    test::require(parse("profile") == Mode::profile && parse("verify") == Mode::verify, "parse");
    test::require(parse(nullptr) == Mode::off && parse("1") == Mode::off && parse("x") == Mode::off,
                  "step 1 not built: 1 and unknown values are off");
    std::puts("draw_delta_test OK");
    return 0;
}
