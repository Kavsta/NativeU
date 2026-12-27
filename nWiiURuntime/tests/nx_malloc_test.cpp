// nxmalloc (2026-12-23) NWIIU_NX_MALLOC=1: hot-path allocation cuts. Synthetic data only.
//  - FlatMap / FlatSet answer exactly like std::map / std::unordered_set over random insert / find / clear
//    sequences, keep their capacity across clear() and stop growing after warm-up.
//  - CallQueue gives the deque's front / pop_front / empty sequence.
//  - decide_binds with the word on returns the same decisions as off over random draw streams (pass resets
//    via BindState::reset vs a fresh BindState), and allocates nothing per frame after warm-up.
//  - Stream::references is the same with the flat set; a record/clear frame cycle allocates nothing.
//  - make_draw_use is identical on/off, also from several threads at once (thread-local scratch; TSan build).
// Allocation counting: this binary replaces the global operator new and counts calls per thread.
#include "runtime/call_queue.h"
#include "runtime/flat_table.h"
#include "runtime/gpu_stream.h"
#include "runtime/nx_malloc_mode.h"
#include "runtime/snap_plan.h"
#include "test_support.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <new>
#include <random>
#include <thread>
#include <unordered_set>
#include <vector>

namespace {
thread_local uint64_t t_news = 0;
}

void* operator new(std::size_t n) {
    ++t_news;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

using namespace nwii::runtime;
using namespace nwii::runtime::stream;
namespace nxm = nwii::runtime::nxmalloc;
namespace rt = nwii::runtime::rthread;

namespace {
Handle H(uintptr_t n) { return reinterpret_cast<Handle>(n * 16); }

void test_mode_parse() {
    test::require(nxm::parse_mode(nullptr) == 0 && nxm::parse_mode("") == 0 && nxm::parse_mode("0") == 0,
                  "unset / empty / 0 = off");
    test::require(nxm::parse_mode("1") == 1, "1 = on");
    nxm::set_mode_for_test(1);
    test::require(nxm::on(), "set on");
    nxm::set_mode_for_test(0);
    test::require(!nxm::on(), "set off");
}

void test_flat_map_matches_std_map() {
    std::mt19937_64 rng(7);
    flat::FlatMap<std::pair<uint64_t, uint64_t>, uint64_t> fm;
    std::map<std::pair<uint64_t, uint64_t>, uint64_t> sm;
    for (int round = 0; round < 200; ++round) {
        const int ops = 1 + static_cast<int>(rng() % 400);
        for (int i = 0; i < ops; ++i) {
            const std::pair<uint64_t, uint64_t> k{rng() % 64 * 0x1000, rng() % 8 * 0x1000};
            if (rng() % 3 == 0) {
                const uint64_t v = rng();
                const bool fresh = fm.insert_or_assign(k, v);
                test::require(fresh == (sm.find(k) == sm.end()), "insert reports new keys like std::map");
                sm[k] = v;
            } else {
                const auto* f = fm.find(k);
                const auto it = sm.find(k);
                test::require((f == nullptr) == (it == sm.end()), "find presence");
                if (f) test::require(*f == it->second, "find value");
            }
        }
        test::require(fm.size() == sm.size(), "size");
        if (rng() % 2 == 0) {
            fm.clear();
            sm.clear();
            test::require(fm.empty(), "clear empties");
        }
    }
}

void test_flat_set_matches_unordered_set_and_keeps_capacity() {
    std::mt19937_64 rng(11);
    flat::FlatSet<Handle> fs;
    std::unordered_set<Handle> us;
    size_t cap_after_warm = 0;
    for (int frame = 0; frame < 500; ++frame) {
        const int n = 50 + static_cast<int>(rng() % 150);  // <= 200 distinct handles per frame
        if (frame == 0)  // warm-up frame: the largest live set
            for (uintptr_t i = 1; i <= 200; ++i) fs.insert(H(i)), us.insert(H(i));
        for (int i = 0; i < n; ++i) {
            const Handle h = H(1 + rng() % 200);
            fs.insert(h);
            us.insert(h);
        }
        for (uintptr_t i = 0; i < 260; ++i)
            test::require(fs.count(H(i)) == us.count(H(i)), "set membership like std::unordered_set");
        fs.clear();
        us.clear();
        for (uintptr_t i = 0; i < 260; ++i) test::require(fs.count(H(i)) == 0, "cleared set is empty");
        if (frame == 20) cap_after_warm = fs.capacity();
        if (frame > 20) test::require(fs.capacity() == cap_after_warm, "capacity stable after warm-up");
    }
    test::require(cap_after_warm <= 512, "capacity bounded (<= 2x max live rounded up)");
    // generation wrap: many clears stay correct
    flat::FlatSet<Handle> w;
    for (int i = 0; i < 100000; ++i) {
        w.insert(H(i % 7 + 1));
        test::require(w.count(H(i % 7 + 1)) == 1 && w.size() == 1, "insert after clear");
        w.clear();
    }
}

void test_call_queue_matches_deque() {
    std::mt19937 rng(3);
    for (int round = 0; round < 500; ++round) {
        const size_t n = 1 + rng() % 6;
        std::vector<std::pair<uint32_t, uint32_t>> calls;
        for (size_t i = 0; i < n; ++i) calls.emplace_back(rng(), rng());
        CallQueue q{calls.begin(), calls.end()};
        std::deque<std::pair<uint32_t, uint32_t>> d{calls.begin(), calls.end()};
        CallQueue moved = std::move(q);
        while (!d.empty()) {
            test::require(!moved.empty() && moved.size() == d.size(), "same length");
            test::require(moved.front() == d.front(), "same front");
            moved.pop_front();
            d.pop_front();
        }
        test::require(moved.empty(), "both drained");
    }
    CallQueue one{{0x02001000u, 7u}};
    test::require(one.size() == 1 && one.front().first == 0x02001000u && one.front().second == 7u, "single call");
    const uint64_t before = t_news;
    CallQueue two{{1u, 2u}, {3u, 4u}};
    CallQueue two_moved = std::move(two);
    test::require(t_news == before, "one or two calls: no heap allocation (deque: map + node)");
    test::require(two_moved.front().second == 2u, "moved queue keeps its calls");
}

// Random frame of draws: pipelines/samplers from small pools so repeats and changes both happen.
struct Frame {
    Stream s;
    std::vector<bool> pass_start;
};
void build_frame(Frame& f, std::mt19937& rng) {
    f.s.clear();
    f.pass_start.clear();
    const int draws = 20 + static_cast<int>(rng() % 60);
    for (int i = 0; i < draws; ++i) {
        DrawRec r;
        r.pipeline = H(900 + rng() % 3);
        r.colors[0] = H(1);
        r.color_count = 1;
        r.vs_count = rng() % 3 == 0 ? 1 + rng() % 2 : 0;
        r.vs_first = static_cast<uint32_t>(f.s.tex_pool().size());
        for (uint32_t k = 0; k < r.vs_count; ++k) f.s.push_tex(H(20 + rng() % 3), H(800));
        r.ps_count = rng() % 4;
        r.ps_first = static_cast<uint32_t>(f.s.tex_pool().size());
        for (uint32_t k = 0; k < r.ps_count; ++k) f.s.push_tex(H(30 + rng() % 4), H(800 + rng() % 2));
        r.dyn.stencil_ref = rng() % 2;
        f.s.add_draw(r);
        f.pass_start.push_back(i == 0 || rng() % 9 == 0);
    }
}

void test_decide_binds_on_equals_off() {
    std::mt19937 rng(5);
    Frame f;
    BindState on_state, off_state;
    for (int frame = 0; frame < 300; ++frame) {
        build_frame(f, rng);
        for (size_t i = 0; i < f.s.draws().size(); ++i) {
            if (f.pass_start[i]) {
                on_state.reset();
                off_state = BindState{};
            }
            nxm::set_mode_for_test(0);
            const auto a = decide_binds(off_state, f.s, f.s.draws()[i]);
            nxm::set_mode_for_test(1);
            const auto b = decide_binds(on_state, f.s, f.s.draws()[i]);
            test::require(a.pipeline == b.pipeline && a.vs_samplers == b.vs_samplers &&
                              a.ps_samplers == b.ps_samplers && a.dyn == b.dyn,
                          "decide_binds: same decision with the word on");
            test::require(on_state.vs == off_state.vs && on_state.ps == off_state.ps &&
                              on_state.have_vs == off_state.have_vs && on_state.have_ps == off_state.have_ps &&
                              on_state.pipeline == off_state.pipeline,
                          "decide_binds: same bind state");
        }
    }
    nxm::set_mode_for_test(0);
}

void test_frames_allocate_nothing_after_warmup() {
    nxm::set_mode_for_test(1);
    std::mt19937 rng(9);
    Frame f;  // Stream built with the word on: flat refs
    BindState st;
    uint64_t late = 0;
    for (int frame = 0; frame < 400; ++frame) {
        const uint64_t before = t_news;
        build_frame(f, rng);
        for (size_t i = 0; i < f.s.draws().size(); ++i) {
            if (f.pass_start[i]) st.reset();
            decide_binds(st, f.s, f.s.draws()[i]);
            test::require(f.s.references(H(1)), "draw target referenced");
        }
        if (frame >= 200) late += t_news - before;
    }
    test::require(late == 0, "record + bind frames: 0 allocations after warm-up (word on)");
    // Control: the word off allocates per draw (the census' decide_binds site).
    nxm::set_mode_for_test(0);
    Frame g;
    BindState st2;
    build_frame(g, rng);
    const uint64_t before = t_news;
    for (size_t i = 0; i < g.s.draws().size(); ++i) {
        if (g.pass_start[i]) st2 = BindState{};
        decide_binds(st2, g.s, g.s.draws()[i]);
    }
    test::require(t_news > before, "control: off path allocates");
}

void test_stream_references_on_equals_off() {
    std::mt19937 rng(13);
    nxm::set_mode_for_test(1);
    Stream on;
    nxm::set_mode_for_test(0);
    Stream off;
    for (int frame = 0; frame < 100; ++frame) {
        for (int i = 0; i < 40; ++i) {
            const Handle a = H(1 + rng() % 50), b = H(1 + rng() % 50);
            switch (rng() % 4) {
            case 0:
                on.push_tex(a, b);
                off.push_tex(a, b);
                break;
            case 1:
                on.add_clear(a, {});
                off.add_clear(a, {});
                break;
            case 2:
                on.add_clear_depth(a, {});
                off.add_clear_depth(a, {});
                break;
            default:
                on.add_copy(a, b);
                off.add_copy(a, b);
            }
        }
        for (uintptr_t i = 0; i < 60; ++i)
            test::require(on.references(H(i)) == off.references(H(i)), "references() same with flat refs");
        test::require(!on.references(nullptr) && !off.references(nullptr), "null never referenced");
        on.clear();
        off.clear();
        test::require(!on.references(H(1 + rng() % 50)), "cleared stream references nothing");
    }
}

void test_make_draw_use_on_equals_off_threads() {
    std::vector<LatteVertexInput> inputs(3);
    inputs[0].buffer = 0; inputs[0].offset = 0; inputs[0].data_format = 47;
    inputs[1].buffer = 0; inputs[1].offset = 12; inputs[1].data_format = 29;
    inputs[2].buffer = 3; inputs[2].offset = 0; inputs[2].data_format = 26;
    const std::vector<uint8_t> instance{0, 0, 1};
    const std::vector<uint32_t> vs_slots{1}, ps_slots{0, 5};
    const std::vector<LatteUniformBlockRef> vrefs{{2, 9}, {2, 0}, {2, 3}, {2, 40}, {4, 1}};
    const std::vector<LatteUniformBlockRef> prefs{{2, 0}, {1, 7}, {1, 2}};
    const std::vector<uint32_t> vfb{6}, pfb{1};
    nxm::set_mode_for_test(0);
    const auto ref = rt::make_draw_use(77, inputs, instance, vs_slots, ps_slots, vrefs, prefs, vfb, pfb);
    nxm::set_mode_for_test(1);
    test::require(rt::make_draw_use(77, inputs, instance, vs_slots, ps_slots, vrefs, prefs, vfb, pfb) == ref,
                  "make_draw_use identical with the word on");
    // Per-variant references computed with the word off, then 4 threads build them concurrently with it on.
    nxm::set_mode_for_test(0);
    std::vector<rt::DrawUse> expect;
    for (uint32_t v = 0; v < 50; ++v) {
        auto m = vrefs;
        m[0].vector = v;
        expect.push_back(rt::make_draw_use(77, inputs, instance, vs_slots, ps_slots, m, prefs, vfb, pfb));
    }
    nxm::set_mode_for_test(1);
    std::atomic<int> bad{0};
    std::vector<std::thread> ts;
    for (int t = 0; t < 4; ++t) {
        ts.emplace_back([&, t] {
            std::vector<LatteUniformBlockRef> mine = vrefs;
            for (int i = 0; i < 2000; ++i) {
                const uint32_t v = static_cast<uint32_t>((i + t) % 50);
                mine[0].vector = v;
                if (!(rt::make_draw_use(77, inputs, instance, vs_slots, ps_slots, mine, prefs, vfb, pfb) == expect[v]))
                    bad.fetch_add(1);
            }
        });
    }
    for (auto& th : ts) th.join();
    test::require(bad.load() == 0, "thread-local ref scratch: no cross-thread mixing");
    nxm::set_mode_for_test(0);
}
}  // namespace

int main() {
    test_mode_parse();
    test_flat_map_matches_std_map();
    test_flat_set_matches_unordered_set_and_keeps_capacity();
    test_call_queue_matches_deque();
    test_decide_binds_on_equals_off();
    test_frames_allocate_nothing_after_warmup();
    test_stream_references_on_equals_off();
    test_make_draw_use_on_equals_off_threads();
    std::puts("nx_malloc_test: ok");
    return 0;
}
