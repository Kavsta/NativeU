// yoshiroll2: NWIIU_STREAM_OUT_LIVE registry (runtime/gpu_written.h), synthetic data only.
#include "runtime/gpu_written.h"
#include "test_support.h"

#include <array>
#include <cstdio>
#include <map>
#include <optional>
#include <vector>

namespace gw = nwii::runtime::gpuwritten;

namespace {

// A queued-renderer model: a frame queues a chain of stream-out passes, pass p reads
// buffer p (address base + p * size) and writes buffer p + 1 as input + add[p] (one value
// per buffer). The guest thread queues every pass first (copying its input by value unless
// the registry says it is GPU-written), then the render thread runs them in order.
// Returns the final buffer per frame.
std::vector<int> run_chain(bool live, int frames, int passes) {
    constexpr uint32_t base = 0x26DA0000u, size = 0x3180u;
    std::map<uint32_t, int> memory;  // buffer address -> value
    memory[base] = 1;                // CPU-written source of pass 0
    gw::GpuWrittenRanges reg;
    std::vector<int> finals;
    for (int f = 0; f < frames; ++f) {
        struct Cmd {
            uint32_t in, out;
            int add;
            std::optional<int> copied;
        };
        std::vector<Cmd> queue;
        for (int p = 0; p < passes; ++p) {
            Cmd c{base + p * size, base + (p + 1) * size, (f + p) % 3, std::nullopt};
            if (!(live && reg.overlaps(c.in, size))) c.copied = memory[c.in];  // queue-time copy
            if (live) reg.note(c.out, size, static_cast<uint64_t>(f));
            queue.push_back(c);
        }
        for (const auto& c : queue) {  // render thread, in order
            const int in = c.copied ? *c.copied : memory[c.in];
            memory[c.out] = in + c.add;
        }
        finals.push_back(memory[base + passes * size]);
    }
    return finals;
}

int expected(int f, int passes) {
    int v = 1;
    for (int p = 0; p < passes; ++p) v += (f + p) % 3;
    return v;
}

}  // namespace

int main() {
    // Registry basics.
    gw::GpuWrittenRanges r(4, 10);
    test::require(!r.overlaps(0x1000, 16), "empty registry overlaps nothing");
    r.note(0x1000, 0x100, 1);
    test::require(r.overlaps(0x1000, 1) && r.overlaps(0x10FF, 1) && r.overlaps(0xF00, 0x101),
                  "inside / last byte / straddling start");
    test::require(!r.overlaps(0x1100, 4) && !r.overlaps(0xF00, 0x100), "adjacent ranges do not overlap");
    test::require(!r.overlaps(0x1000, 0), "zero-size read");
    r.note(0x1000, 0x100, 5);
    test::require(r.size() == 1 && r.noted() == 1, "same range again refreshes, no duplicate");
    r.note(0x8000, 0x10, 6);
    test::require(r.overlaps(0x8008, 4) && !r.overlaps(0x2000, 0x100),
                  "gap between two ranges inside the bounding box");
    r.age(16);
    test::require(r.size() == 1 && !r.overlaps(0x1000, 4) && r.overlaps(0x8000, 4),
                  "range unwritten for more than keep swaps dropped");
    for (uint32_t i = 0; i < 6; ++i) r.note(0x20000 + i * 0x100, 0x10, 20 + i);
    test::require(r.size() == 4, "bounded");
    test::require(!r.overlaps(0x20000, 4) && r.overlaps(0x20500, 4), "stalest evicted first");
    test::require(!r.overlaps(0xFFFFFFF0u, 0x10), "top of the address space");
    r.note(0xFFFFFFF0u, 0x10, 30);
    test::require(r.overlaps(0xFFFFFFFFu, 1), "range ending at 2^32");

    // Chain model: queue-time copies lag one frame per hop (the bug); live reads of
    // GPU-written ranges give the in-order result every frame (the fix).
    const int frames = 12, passes = 6;
    const auto lagged = run_chain(false, frames, passes);
    const auto fixed = run_chain(true, frames, passes);
    int lag_wrong = 0;
    for (int f = 0; f < frames; ++f) {
        if (lagged[f] != expected(f, passes)) ++lag_wrong;
        if (f >= 1)  // frame 0: the registry learns the chain while it is queued
            test::require(fixed[f] == expected(f, passes), "live chain = in-order result");
    }
    test::require(lag_wrong > 0, "the model reproduces the lag without the word");
    // Frame 0 is already right: every pass notes its output before the next pass is queued.
    test::require(fixed[0] == expected(0, passes), "first frame in order too");
    std::puts("gpu_written_test OK");
    return 0;
}
