// nxdraw: the deko3d bind shadow (nx/bind_shadow.h), synthetic command streams.
// A reference "GPU" executes only the emitted binds; every draw must see exactly the state a no-shadow
// stream gives it. Covers the invalidation rules: reset at pass begin, unset slots, partial texture windows,
// byte-equal uniform pushes, short zero-fill.
#undef NDEBUG
#include "nx/bind_shadow.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <vector>

using namespace nwii::nx::shadow;

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

namespace {
struct Gpu {
    uint64_t vtx[16]{}; uint32_t vsz[16]{}; uint64_t idx{}; uint32_t ifmt{};
    uint32_t tex[2][32]{}; float vp[6]{}; uint32_t sc[4]{}; float bc[4]{};
    int emitted{0};
    void clear() { *this = Gpu{}; }
};
bool same(const Gpu& a, const Gpu& b) {
    for (int i = 0; i < 16; ++i) if (a.vtx[i] != b.vtx[i] || a.vsz[i] != b.vsz[i]) return false;
    for (int s = 0; s < 2; ++s) for (int i = 0; i < 32; ++i) if (a.tex[s][i] != b.tex[s][i]) return false;
    for (int i = 0; i < 6; ++i) if (a.vp[i] != b.vp[i]) return false;
    for (int i = 0; i < 4; ++i) if (a.sc[i] != b.sc[i] || a.bc[i] != b.bc[i]) return false;
    return a.idx == b.idx && a.ifmt == b.ifmt;
}
}  // namespace

static void test_basic() {
    BindShadow s;
    require(s.vtx(0, 0x1000, 64), "first vtx bind emitted");
    require(!s.vtx(0, 0x1000, 64), "same vtx bind dropped");
    require(s.vtx(0, 0x1000, 128), "size change emitted");
    require(s.vtx(0, 0x2000, 128), "addr change emitted");
    require(s.vtx(1, 0x2000, 128), "other slot emitted");
    require(s.idx(1, 0x40) && !s.idx(1, 0x40) && s.idx(0, 0x40) && s.idx(0, 0x80), "index rules");
    float vp[6] = {0, 0, 1280, 720, 0, 1};
    require(s.viewport(vp) && !s.viewport(vp), "viewport");
    vp[3] = 360;
    require(s.viewport(vp), "viewport change");
    require(s.scissor(0, 0, 10, 10) && !s.scissor(0, 0, 10, 10) && s.scissor(0, 0, 10, 11), "scissor");
    const float bc[4] = {0, 0, 0, 1};
    require(s.blend_const(bc) && !s.blend_const(bc), "blend const");
    s.reset();
    require(s.vtx(0, 0x2000, 128) && s.idx(0, 0x80) && s.viewport(vp) && s.scissor(0, 0, 10, 11) && s.blend_const(bc),
            "reset forgets everything");
}

static void test_pass_viewport() {
    BindShadow s;
    const float vp[6] = {0, 0, 1280, 720, 0, 1};
    s.note_pass_viewport(vp, 1280, 720);
    require(!s.viewport(vp), "viewport equal to the pass default dropped");
    require(!s.scissor(0, 0, 1280, 720), "scissor equal to the pass default dropped");
    require(s.scissor(0, 0, 640, 720), "different scissor emitted");
}

static void test_tex_windows() {
    BindShadow s;
    uint32_t h[6] = {10, 11, 12, 13, 14, 15};
    auto w = s.tex(1, 0, h, 6);
    require(w.first == 0 && w.count == 6, "first bind all");
    w = s.tex(1, 0, h, 6);
    require(w.count == 0, "repeat dropped");
    h[3] = 99;
    w = s.tex(1, 0, h, 6);
    require(w.first == 3 && w.count == 1, "only slot 3");
    h[1] = 77; h[4] = 88;
    w = s.tex(1, 0, h, 6);
    require(w.first == 1 && w.count == 4, "window spans first..last changed");
    w = s.tex(0, 0, h, 6);
    require(w.first == 0 && w.count == 6, "vertex stage has its own shadow");
    w = s.tex(1, 2, h + 2, 2);
    require(w.count == 0, "sub-range inside already bound dropped");
    w = s.tex(1, 30, h, 6);
    require(w.first == 30 && w.count == 6, "out of range always emitted");
    w = s.tex(1, 30, h, 6);
    require(w.count == 6, "out of range never shadowed");
    s.reset();
    w = s.tex(1, 0, h, 6);
    require(w.count == 6, "reset");
}

static void test_bytes() {
    ByteShadow b;
    const uint8_t a[8] = {1, 2, 3, 4, 5, 6, 7, 8}, c[8] = {1, 2, 3, 4, 5, 6, 7, 9};
    require(!b.same_as_last(0, 0, a, 8), "nothing recorded yet");
    b.record(0, 0, a, 8);
    require(b.same_as_last(0, 0, a, 8), "same bytes");
    require(!b.same_as_last(0, 0, c, 8), "changed byte");
    require(!b.same_as_last(0, 0, a, 4), "shorter push is not equal");
    require(!b.same_as_last(0, 1, a, 8) && !b.same_as_last(1, 0, a, 8), "other bindings independent");
    require(!b.same_as_last(7, 0, a, 8) && !b.same_as_last(0, 9, a, 8), "bad index never equal");
    b.record(0, 0, c, 8);
    require(!b.same_as_last(0, 0, a, 8) && b.same_as_last(0, 0, c, 8), "record replaces");
    // unisize: a push copied with a hole set only matches a later push with the same hole set
    b.record(0, 2, a, 8, 0x1000);
    require(b.same_as_last(0, 2, a, 8, 0x1000), "same bytes + same hole set");
    require(!b.same_as_last(0, 2, a, 8, 0x2000), "other hole set is a different push");
    require(!b.same_as_last(0, 2, a, 8), "full push after a holed one is a different push");
    b.record(0, 2, a, 8);
    require(!b.same_as_last(0, 2, a, 8, 0x1000) && b.same_as_last(0, 2, a, 8), "holed push after a full one differs");
    b.reset();
    require(!b.same_as_last(0, 0, c, 8), "reset");
    require(zero_fill_to(20, 256, false) == 256 && zero_fill_to(20, 256, true) == 32 && zero_fill_to(256, 256, true) == 256 &&
            zero_fill_to(250, 256, true) == 256 && zero_fill_to(0, 256, true) == 0,
            "zero fill rule");
}

static void test_trim() {
    uint32_t a[64] = {};
    require(trimmed_length(a, sizeof a) == 16, "all zero keeps one vec4");
    a[5] = 1;  // vec4 index 1
    require(trimmed_length(a, sizeof a) == 32, "trailing zero vec4s dropped");
    a[63] = 7;
    require(trimmed_length(a, sizeof a) == 256, "last vec4 live: nothing dropped");
    a[63] = 0; a[40] = 3;  // vec4 index 10
    require(trimmed_length(a, sizeof a) == 176, "last non-zero vec4 10 -> 11 vec4");
    require(trimmed_length(a, 24) == 24, "ragged length untouched");
    require(trimmed_length(a, 16) == 16, "one vec4");
    // nxface: trimmed push zero-fills the whole bound (padded) range, never only to the next vec4.
    require(zero_fill_to(32, 256, true, true) == 256 && zero_fill_to(32, 256, true, false) == 32 &&
                zero_fill_to(32, 256, false, true) == 256,
            "trimmed push zero-fills to the bound size");
    {   // ring slot holding stale bytes of an earlier frame: what the shader reads in [0, bound size)
        uint8_t ring[256]; std::memset(ring, 0xAB, sizeof ring);
        uint32_t big[64 * 4] = {}; big[0] = 7; big[1] = 8;  // 1 KiB push, live in vec4 0 only
        const uint32_t len = trimmed_length(big, sizeof big), size = 256;
        std::memcpy(ring, big, len);
        std::memset(ring + len, 0, zero_fill_to(len, size, true, true) - len);
        bool stale = false;
        for (uint32_t i = 16; i < size; ++i) stale |= ring[i] != 0;
        require(!stale, "no stale ring bytes visible inside the bound range after a trimmed push");
    }
    // equal trimmed pushes are byte-equal pushes
    ByteShadow b;
    b.record(0, 0, a, trimmed_length(a, sizeof a));
    uint32_t c[64] = {}; c[5] = 1; c[40] = 3;
    require(b.same_as_last(0, 0, c, trimmed_length(c, sizeof c)), "same live range equal after trim");
    c[0] = 9;
    require(!b.same_as_last(0, 0, c, trimmed_length(c, sizeof c)), "live word change differs");
}

// Random stream: passes of binds + draws; the shadowed emit stream reproduces the plain stream's GPU state at every draw.
static void test_random_equivalence() {
    std::mt19937 rng(12345);
    for (int round = 0; round < 200; ++round) {
        BindShadow sh;
        Gpu plain, shadowed;
        long dropped = 0, total = 0;
        for (int pass = 0; pass < 6; ++pass) {
            sh.reset();  // pass begin: the real GPU keeps its state, which only makes drops conservative-safe
            for (int ev = 0; ev < 80; ++ev) {
                const int kind = int(rng() % 6);
                ++total;
                if (kind == 0) {
                    const uint32_t slot = rng() % 3; const uint64_t addr = 0x1000 + (rng() % 3) * 0x100; const uint32_t size = 64 * (1 + rng() % 2);
                    plain.vtx[slot] = addr; plain.vsz[slot] = size;
                    if (sh.vtx(slot, addr, size)) { shadowed.vtx[slot] = addr; shadowed.vsz[slot] = size; } else ++dropped;
                } else if (kind == 1) {
                    const uint32_t f = rng() % 2; const uint64_t a = 0x40 * (1 + rng() % 3);
                    plain.ifmt = f; plain.idx = a;
                    if (sh.idx(f, a)) { shadowed.ifmt = f; shadowed.idx = a; } else ++dropped;
                } else if (kind == 2) {
                    const uint32_t stage = rng() % 2, first = rng() % 3, n = 1 + rng() % 4;
                    uint32_t hnd[4];
                    for (uint32_t i = 0; i < n; ++i) { hnd[i] = 1 + rng() % 3; plain.tex[stage][first + i] = hnd[i]; }
                    const Window w = sh.tex(stage, first, hnd, n);
                    if (w.count == 0) ++dropped;
                    for (uint32_t i = 0; i < w.count; ++i) shadowed.tex[stage][w.first + i] = hnd[w.first - first + i];
                } else if (kind == 3) {
                    const float vp[6] = {0, 0, float(1 + rng() % 2), 1, 0, 1};
                    for (int i = 0; i < 6; ++i) plain.vp[i] = vp[i];
                    if (sh.viewport(vp)) { for (int i = 0; i < 6; ++i) shadowed.vp[i] = vp[i]; } else ++dropped;
                } else if (kind == 4) {
                    const uint32_t x = rng() % 2, w = 1 + rng() % 2;
                    const uint32_t sc[4] = {x, 0, w, 1};
                    for (int i = 0; i < 4; ++i) plain.sc[i] = sc[i];
                    if (sh.scissor(sc[0], sc[1], sc[2], sc[3])) { for (int i = 0; i < 4; ++i) shadowed.sc[i] = sc[i]; } else ++dropped;
                } else {
                    require(same(plain, shadowed), "draw sees the same state");
                }
            }
        }
        require(same(plain, shadowed), "end state equal");
        require(dropped > 0 && dropped < total, "some binds dropped, some emitted");
    }
}

int main() {
    test_basic();
    test_pass_viewport();
    test_tex_windows();
    test_bytes();
    test_trim();
    test_random_equivalence();
    std::puts("nx_bind_shadow_test ok");
    return 0;
}
