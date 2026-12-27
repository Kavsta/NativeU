// nxsnapspan step 0: NWIIU_NX_READ32_CENSUS (runtime/read32_census.h). Counts per site tag: RenderMemory reads with
// an overlay bound (and how many the overlay served), SnapView::find calls, flush across threads, the rd32: line.
// Negative controls: word off counts nothing; a read outside every Scope lands on "other", not on the last tag.
#include "runtime/async_render.h"
#include "runtime/read32_census.h"
#include "test_support.h"

#include <array>
#include <string>
#include <thread>
#include <vector>

using namespace nwii::runtime;
namespace rc = nwii::runtime::rd32census;

namespace {

struct Rig {
    GuestMemory memory;
    rthread::SnapArena arena{4096};
    uint64_t offset{};
    uint8_t* to{};
    std::array<rthread::SnapRange, 1> ranges{};
    Rig() {
        memory.map(0x30000, 0x2000, {true, true, false});
        for (uint32_t i = 0; i < 0x2000; i += 4) memory.write32(0x30000 + i, 0x01000000u + i, 0);
        to = arena.alloc(0x40, 1, [] { return uint64_t{0}; }, [](uint64_t) { return true; }, &offset);
        test::require(to != nullptr, "copy fits");
        memory.read_bytes(0x30100, std::span<uint8_t>(to, 0x40), 0);
        ranges = {{{0x30100, 0x40, offset}}};
    }
};

uint64_t field(const rc::Snapshot& a, const rc::Snapshot& b, rc::Tag t, rc::Field f) { return a.c[t][f] - b.c[t][f]; }

void check_counts() {
    Rig rig;
    RenderMemory view(rig.memory);
    const rthread::SnapView snap(rig.ranges.data(), rig.ranges.size(), rig.arena.base());
    view.overlay(&snap);

    rc::set_on_for_test(false);
    rc::flush_this_thread();
    auto s0 = rc::snapshot();
    for (int i = 0; i < 100; ++i) (void)view.read32(0x30104, 0);
    rc::flush_this_thread();
    auto s1 = rc::snapshot();
    for (uint32_t t = 0; t < rc::kTags; ++t)
        for (uint32_t f = 0; f < rc::kFields; ++f)
            test::require(s1.c[t][f] == s0.c[t][f], "word off: nothing counted");

    rc::set_on_for_test(true);
    {
        rc::Scope scope(rc::kDesc);
        test::require(rc::t_tag == rc::kDesc, "scope sets the tag");
        for (uint32_t i = 0; i < 9; ++i) (void)view.read32(0x30100 + i * 4, 0);  // 9 hits
        (void)view.read32(0x30400, 0);                                            // miss (live)
        {
            rc::Scope inner(rc::kSampler);
            (void)view.read16(0x30106, 0);
            (void)view.read8(0x30107, 0);
            (void)view.captured_span(0x30100, 0x40);
        }
        test::require(rc::t_tag == rc::kDesc, "inner scope restores the outer tag");
    }
    test::require(rc::t_tag == rc::kOther, "outer scope restores other");
    {
        rc::Scope target(rc::kTarget);
        {
            rc::DescScope d;
            test::require(rc::t_tag == rc::kTarget, "descriptor helper inside a target scope stays target");
        }
        rc::Scope sampler(rc::kSampler);
        {
            rc::DescScope d;
            test::require(rc::t_tag == rc::kDesc, "descriptor helper elsewhere is desc");
        }
        test::require(rc::t_tag == rc::kSampler, "DescScope restores");
    }
    (void)view.read32(0x30104, 0);  // no scope: other
    std::array<uint8_t, 8> bytes{};
    view.read_bytes(0x30138, bytes, 0);
    (void)view.flat_span(0x30100, 0x40);
    rc::flush_this_thread();
    auto s2 = rc::snapshot();
    test::require(field(s2, s1, rc::kDesc, rc::kRd) == 10, "desc: 10 reads");
    test::require(field(s2, s1, rc::kDesc, rc::kRdHit) == 9, "desc: 9 served by the overlay");
    test::require(field(s2, s1, rc::kDesc, rc::kFd) == 10, "desc: one find per word read");
    test::require(field(s2, s1, rc::kDesc, rc::kFdHit) == 9, "desc: 9 finds hit");
    test::require(field(s2, s1, rc::kSampler, rc::kRd) == 3 && field(s2, s1, rc::kSampler, rc::kRdHit) == 3,
                  "sampler: read16 + read8 + captured_span, all hits");
    test::require(field(s2, s1, rc::kOther, rc::kRd) == 3 && field(s2, s1, rc::kOther, rc::kFd) == 3,
                  "unscoped reads land on other");
    test::require(field(s2, s1, rc::kTarget, rc::kRd) == 0, "no stray tag");

    // without an overlay a read makes no find and is not counted as an overlay read
    view.overlay(nullptr);
    {
        rc::Scope scope(rc::kVertex);
        (void)view.read32(0x30104, 0);
    }
    rc::flush_this_thread();
    auto s3 = rc::snapshot();
    test::require(field(s3, s2, rc::kVertex, rc::kRd) == 0 && field(s3, s2, rc::kVertex, rc::kFd) == 0,
                  "no overlay: not counted");

    // sampled time is scaled: after 64 * k finds some time is booked
    view.overlay(&snap);
    {
        rc::Scope scope(rc::kUniform);
        for (int i = 0; i < 64 * 8; ++i) (void)view.read32(0x30104, 0);
    }
    rc::flush_this_thread();
    auto s4 = rc::snapshot();
    test::require(field(s4, s3, rc::kUniform, rc::kRd) == 512, "uniform: 512 reads");
    test::require(field(s4, s3, rc::kUniform, rc::kRdNs) > 0 && field(s4, s3, rc::kUniform, rc::kFdNs) > 0,
                  "sampled time booked");

    const std::string text = rc::line(600, 300, s4, s1);
    test::require(text.rfind("rd32: swap=600 frames=300 ", 0) == 0, "line header");
    test::require(text.find(" desc:0,90%,") != std::string::npos, "desc entry: 10 reads/300 f round to 0, 90 % hits");
    test::require(text.find(" uniform:2,100%,") != std::string::npos, "uniform entry");
    test::require(text.find(" target:") == std::string::npos, "silent tags left out");
    test::require(text.find(" all:") != std::string::npos, "total entry");
    rc::set_on_for_test(false);
}

// Two threads count into the globals; nothing is lost (TSan: no data race on the counters).
void check_threads() {
    Rig rig;
    const rthread::SnapView snap(rig.ranges.data(), rig.ranges.size(), rig.arena.base());
    rc::set_on_for_test(true);
    rc::flush_this_thread();
    const auto s0 = rc::snapshot();
    constexpr int kN = 10000;
    std::vector<std::thread> threads;
    for (int k = 0; k < 2; ++k)
        threads.emplace_back([&, k] {
            RenderMemory view(rig.memory);
            view.overlay(&snap);
            rc::Scope scope(k == 0 ? rc::kIndex : rc::kShader);
            for (int i = 0; i < kN; ++i) (void)view.read32(0x30104, 0);
            // thread exit flushes the remainder
        });
    // the reader snapshots while the threads count (racy read, must be TSan-clean)
    for (int i = 0; i < 50; ++i) (void)rc::snapshot();
    for (auto& t : threads) t.join();
    const auto s1 = rc::snapshot();
    test::require(field(s1, s0, rc::kIndex, rc::kRd) == kN && field(s1, s0, rc::kShader, rc::kRd) == kN,
                  "both threads' reads arrive after exit");
    test::require(field(s1, s0, rc::kIndex, rc::kFd) == kN, "finds per thread");
    rc::set_on_for_test(false);
}

}  // namespace

int main() {
    check_counts();
    check_threads();
    std::puts("read32_census_test OK");
    return 0;
}
