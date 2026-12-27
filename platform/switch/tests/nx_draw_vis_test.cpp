// nxvis (nx/draw_vis.h): record block, counter differences, dead state, prefix, stability, report. Synthetic.
#include "nx/draw_vis.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace nwii::nx::drawvis;

static void require(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); }
}
static bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

static Pass pass(uint64_t frame, uint32_t w, const std::vector<uint64_t>& chains) {
    Pass p;
    p.frame = frame;
    p.cls = ClassKey{w, w, 1, 1, true};
    for (size_t i = 0; i < chains.size(); ++i) p.draws.push_back(Draw{chains[i], 7, 3, uint32_t(i), false});
    return p;
}

int main() {
    require(enabled_from_env("profile") && !enabled_from_env(nullptr) && !enabled_from_env("1") &&
                !enabled_from_env("off"), "word");
    {   // record block: one base per pass, one record per draw, capped at kMaxDraws with the overflow counted
        RecordBlock b;
        require(b.base() == 0 && b.draw() == 1 && b.draw() == 2 && b.base() == 3 && b.draw() == 4, "indices");
        b.reset();
        require(b.base() == 0, "reset");
        for (uint32_t i = 0; i < kMaxDraws; ++i) require(b.draw() >= 0, "draw fits");
        require(b.draw() == -1 && b.draw() == -1 && b.overflow() == 2, "overflow counted");
        b.reset();
        for (uint32_t i = 0; i < kMaxPasses; ++i) require(b.base() >= 0, "base fits");
        require(b.base() == -1 && b.draw() == -1, "a pass without a base records no draws");
        require(kRecordBytes == 32 && kBlockBytes == (kMaxDraws + kMaxPasses) * 32, "sizes");
    }
    {   // emission: two reports per record at 16 B each; nothing when the block refuses
        std::vector<std::pair<int, uint64_t>> log;
        auto emit = [&](Counter c, uint64_t off) { log.push_back({int(c), off}); };
        emit_record(3, emit);
        require(log.size() == 2 && log[0].first == int(Counter::clipper) && log[0].second == 96 &&
                    log[1].first == int(Counter::samples) && log[1].second == 112, "report addresses");
        log.clear();
        emit_record(-1, emit);
        require(log.empty(), "no record, no report");
    }
    {   // differences: cumulative counters, across a pass begin and across a 32-bit wrap
        require(delta(100, 100) == 0 && delta(100, 103) == 3 && delta(0xFFFFFFFEu, 1) == 3, "delta");
    }
    {   // dead state
        DeadIn d;
        d.targets = 2; d.color_masks = 0; d.depth_target = true; d.depth_test = true; d.depth_write = false;
        require(dead_state(d), "mask 0, no depth write, no stencil");
        d.color_masks = 0x0F0; require(!dead_state(d), "target 1 written");
        d.color_masks = 0xF00; require(dead_state(d), "a mask of a target that does not exist is ignored");
        d.depth_write = true; require(!dead_state(d), "depth write");
        d.depth_test = false; require(dead_state(d), "depth test off writes no depth");
        d.depth_test = true; d.depth_target = false; require(dead_state(d), "no depth target");
        d.depth_target = true; d.depth_write = false; d.stencil_test = true; d.stencil_write_mask = 0xFF;
        d.stencil_ops_keep = false; require(!dead_state(d), "stencil writes");
        d.stencil_write_mask = 0; require(dead_state(d), "stencil mask 0");
        d.color_masks = 0xF; d.cull_both = true; require(dead_state(d), "both faces culled");
        d.triangles = false; require(!dead_state(d), "face culling does not drop points / lines");
        d.triangles = true; d.cull_both = false; d.raster_off = true; require(dead_state(d), "raster off");
    }
    {   // prefix against a model: equal frames = all draws; a change at k = k; only the same class and ordinal
        const std::vector<uint64_t> a{1, 2, 3, 4, 5};
        Census c;
        std::vector<uint32_t> one(5, 1);
        c.add(pass(1, 512, a), one, one);
        c.add(pass(2, 512, a), one, one);
        require(c.totals().prefix == 5, "equal frames");
        c.add(pass(3, 512, {1, 2, 9, 4, 5}), one, one);
        require(c.totals().prefix == 5 + 2, "change at 2");
        c.add(pass(4, 256, a), one, one);
        require(c.totals().prefix == 7, "another class has no previous pass");
        c.add(pass(6, 512, {1, 2, 9, 4, 5}), one, one);
        require(c.totals().prefix == 7, "a skipped frame is not the previous frame");
        // second pass of a class compares with the second pass of the previous frame
        Census d;
        d.add(pass(1, 512, {1, 2}), {1, 1}, {1, 1});
        d.add(pass(1, 512, {8, 9}), {1, 1}, {1, 1});
        d.add(pass(2, 512, {1, 2}), {1, 1}, {1, 1});
        d.add(pass(2, 512, {8, 7}), {1, 1}, {1, 1});
        require(d.totals().prefix == 3, "ordinals");
    }
    {   // verdicts and stability: keyed by (pipeline, count, first), first draw of a key per frame
        Census c;
        c.add(pass(1, 512, {1, 2, 3}), {0, 5, 0}, {0, 0, 9});
        require(c.totals().clip0 == 2 && c.totals().samp0 == 2 && c.totals().both0 == 1, "verdicts");
        c.add(pass(2, 512, {1, 2, 3}), {0, 0, 4}, {0, 7, 9});
        // clip0 now: draws 0, 1. Previous verdicts: draw 0 was clip0, draw 1 was not.
        require(c.totals().clip0_seen == 2 && c.totals().clip0_stable == 1, "clip stability");
        require(c.totals().samp0_seen == 1 && c.totals().samp0_stable == 1, "samples stability");
    }
    {   // a frame gap: neither the prefix nor a verdict is "the previous frame"
        Census c;
        c.add(pass(1, 512, {1, 2}), {0, 0}, {0, 0});
        c.add(pass(3, 512, {1, 2}), {0, 0}, {0, 0});
        require(c.totals().prefix == 0 && c.totals().clip0_seen == 0 && c.totals().samp0_seen == 0, "gap");
    }
    {   // report: every 300 frames, per class sorted by draws plus total; clip_valid=0 when the counter is dead
        Census c;
        std::string line;
        std::vector<uint32_t> one(2, 1), zero(2, 0);
        for (uint64_t f = 1; f <= 301; ++f) {
            line = c.add(pass(f, 512, {1, 2}), one, zero);
            if (f <= 300) require(line.empty(), "not before 300 frames");
        }
        require(has(line, "nxvis: swap=300 ") && has(line, "class=512x512 f=1 c=1 D ") && has(line, "class=total ") &&
                    has(line, "passes/f=1.00") && has(line, "draws/f=2.0") && has(line, "clip0/f=0.0") &&
                    has(line, "samp0/f=2.0") && has(line, "prefix%=99.7") && has(line, "clip_valid=1"), "report");
        require(c.totals().draws == 2, "the frame after the window starts the next one");
        Census d;
        for (uint64_t f = 1; f <= 301; ++f) line = d.add(pass(f, 512, {1, 2}), zero, one);
        require(has(line, "clip_valid=0"), "dead clipper counter");
    }
    {   // chain hash: any field changes it
        State s;
        const DrawArgs a{false, 3, 1, 0, 0, 0};
        const uint64_t h = chain_hash(s, 1, a);
        require(h == chain_hash(s, 1, a), "stable");
        require(h != chain_hash(s, 2, a), "pipeline");
        require(h != chain_hash(s, 1, DrawArgs{false, 6, 1, 0, 0, 0}), "args");
        auto t = s; t.uni[1][3] = 5; require(h != chain_hash(t, 1, a), "uniform");
        t = s; t.vtx[2] = {1, 2}; require(h != chain_hash(t, 1, a), "vertex bind");
        t = s; t.idx = 9; require(h != chain_hash(t, 1, a), "index bind");
        t = s; t.tex[1][4] = 8; require(h != chain_hash(t, 1, a), "texture");
        t = s; t.dyn[0] = 1; require(h != chain_hash(t, 1, a), "dynamic state");
        t = s; t.tex[0][0] = 3; t.reset_pass(); require(h == chain_hash(t, 1, a), "pass reset");
    }
    std::puts("nx_draw_vis_test ok");
    return 0;
}
