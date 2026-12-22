// nxpic: uniform push binding rule of the Switch SDL_GPU shim (nx/uniform_bind.h), synthetic command streams.
// Models the shim: last push per (stage, slot) stored, bound at pass begin and (rule) on push; a dispatch/draw
// sees whatever is bound for its stage. The batched stream-out flush must give every job its own uniforms.
#undef NDEBUG
#include "nx/uniform_bind.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace nwii::nx::ubo;

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

namespace {
struct Model {
    Pass pass{Pass::none};
    int stored[3]{-1, -1, -1};  // last pushed value per stage (slot 0 only)
    int bound[3]{-1, -1, -1};   // what the GPU would read
    bool legacy{false};         // pre-nxpic rule: compute never bound on push
    void begin(Pass p) {
        pass = p;
        for (int s = 0; s < 3; ++s)
            if (bind_on_begin(p, s)) bound[s] = stored[s];
    }
    void end() { pass = Pass::none; }
    void push(int stage, int value) {
        stored[stage] = value;
        const bool now = legacy ? (pass == Pass::render && stage < 2) : bind_on_push(pass, stage);
        if (now) bound[stage] = value;
    }
};

// NWIIU_SO_BATCH flush shape (wiiu_gpu.h): pushes before the pass for the previous batch, then one compute pass
// with push + dispatch per job. Returns the uniforms each dispatch saw.
std::vector<int> so_batch_flush(Model& m, const std::vector<int>& jobs) {
    std::vector<int> seen;
    m.push(kCompute, 999);  // the last job of an earlier batch
    m.begin(Pass::compute);
    for (int j : jobs) {
        m.push(kCompute, j);
        seen.push_back(m.bound[kCompute]);
    }
    m.end();
    return seen;
}
}  // namespace

int main() {
    // the rule table
    require(bind_on_push(Pass::render, kVertex) && bind_on_push(Pass::render, kFragment), "render: vs/fs now");
    require(!bind_on_push(Pass::render, kCompute), "render: compute waits for its pass");
    require(bind_on_push(Pass::compute, kCompute), "compute: compute now");
    require(!bind_on_push(Pass::compute, kVertex) && !bind_on_push(Pass::compute, kFragment), "compute: vs/fs wait");
    require(!bind_on_push(Pass::none, kVertex) && !bind_on_push(Pass::none, kCompute), "no pass: store only");
    require(bind_on_begin(Pass::compute, kCompute) && !bind_on_begin(Pass::render, kCompute), "begin binds own stage");

    // batched stream-out: every dispatch sees its own job's uniforms
    {
        Model m;
        const auto seen = so_batch_flush(m, {1, 2, 3, 4});
        require(seen == std::vector<int>({1, 2, 3, 4}), "so batch: per-job uniforms");
    }
    // the pre-nxpic rule reproduces the fault: all jobs read the push from before the pass
    {
        Model m;
        m.legacy = true;
        const auto seen = so_batch_flush(m, {1, 2, 3});
        require(seen == std::vector<int>({999, 999, 999}), "legacy rule: stale uniforms (the roll-sheet fault)");
    }
    // synchronous stream-out shape (push before begin) works with both rules
    {
        Model m;
        m.push(kCompute, 7);
        m.begin(Pass::compute);
        require(m.bound[kCompute] == 7, "push then begin");
        m.end();
    }
    // render pass: a push inside the pass reaches the next draw; compute pushes made meanwhile wait
    {
        Model m;
        m.push(kVertex, 5);
        m.begin(Pass::render);
        require(m.bound[kVertex] == 5, "render begin binds vs");
        m.push(kVertex, 6);
        m.push(kCompute, 8);
        require(m.bound[kVertex] == 6 && m.bound[kCompute] == -1, "vs now, compute stored");
        m.end();
        m.begin(Pass::compute);
        require(m.bound[kCompute] == 8, "compute pass picks the stored push");
    }
    std::printf("nx_uniform_bind_test: PASS\n");
    return 0;
}
