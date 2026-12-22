// nxspeed2: async submit ring (synthetic fences): order, throttle, waits, deferred-release sealing, env parsing.
#undef NDEBUG
#include "nx/submit_ring.h"

#include <cstdio>
#include <cstdlib>
#include <set>
#include <vector>

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

using namespace nwii::nx::submit;

struct Gpu {  // fake GPU: item ids it has finished
    std::set<int> finished;
    std::vector<int> waited, retired;
};

int main() {
    // env
    require(depth_from_env(nullptr, 4) == 4, "unset -> default");
    require(depth_from_env("", 4) == 4, "empty -> default");
    require(depth_from_env("0", 4) == 0, "0 -> legacy");
    require(depth_from_env("8", 0) == 8, "8");
    require(depth_from_env("1000", 0) == kMaxDepth, "clamped");
    require(depth_from_env("x", 3) == 3, "junk -> default");

    Gpu g;
    auto signalled = [&](int id) { return g.finished.count(id) != 0; };
    auto wait = [&](int id) { g.waited.push_back(id); g.finished.insert(id); };
    auto retire = [&](int id) { g.retired.push_back(id); };

    // order: polling never retires past an unfinished older submit
    Ring<int> r(4);
    require(r.async(), "depth 4 is async");
    const uint64_t s1 = r.push(1), s2 = r.push(2), s3 = r.push(3);
    require(s1 == 1 && s2 == 2 && s3 == 3, "serials");
    g.finished = {2, 3};
    require(r.poll(signalled, retire) == 0, "1 not done: nothing retires");
    g.finished.insert(1);
    require(r.poll(signalled, retire) == 3 && r.completed() == 3, "all three retire in order");
    require((g.retired == std::vector<int>{1, 2, 3}), "retire order");
    require(r.blocking_waits() == 0, "no blocking waits while polling");

    // wait_for waits only up to the serial asked for
    g = {};
    const uint64_t a = r.push(10);
    r.push(11);
    r.push(12);
    require(r.wait_for(a, wait, retire) == 1, "waits for one");
    require(r.done(a) && !r.done(a + 1) && r.in_flight() == 2, "later ones still in flight");
    require(r.blocking_waits() == 1, "one blocking wait");
    r.wait_for(1000, wait, retire);  // beyond submitted: clamps
    require(r.in_flight() == 0 && r.completed() == r.submitted(), "drained");

    // throttle keeps at most depth in flight
    g = {};
    Ring<int> t(2);
    for (int i = 0; i < 5; ++i) {
        t.push(i);
        t.throttle(wait, retire);
        require(t.in_flight() <= 2, "depth bound");
    }
    require((g.waited == std::vector<int>{0, 1, 2}), "throttle waits oldest first");
    require(t.max_in_flight() == 3, "peak before throttle = depth + 1");

    // legacy depth 0: throttle never waits (the shim waits idle itself)
    Ring<int> l(0);
    l.push(1);
    require(!l.async() && l.throttle(wait, retire) == 0, "legacy no throttle");
    l.all_idle(retire);
    require(l.completed() == 1 && l.in_flight() == 0, "idle retires all");

    // deferred releases: not before seal, not before the sealed serial completes
    g = {};
    Ring<int> d(4);
    int freed = 0;
    d.push(1);                              // submit A names the object
    d.defer([&] { ++freed; });              // released while a command buffer is still open
    d.seal();                               // (shim: open == 0 now) sealed with serial 1... but B is recorded later:
    require(d.run_ready() == 0, "A in flight: kept");
    d.push(2);                              // B submitted after the seal cannot name it (object already released)
    g.finished = {1};
    d.poll(signalled, retire);
    require(d.run_ready() == 1 && freed == 1, "freed once A completed (B still in flight)");
    require(d.in_flight() == 1, "B still in flight");

    // unsealed release stays queued even if everything completed (a command buffer is still open)
    d.defer([&] { ++freed; });
    d.wait_for(d.submitted(), wait, retire);
    require(d.run_ready() == 0 && freed == 1, "unsealed: kept while a command buffer is open");
    d.push(3);  // the open command buffer is submitted
    d.seal();
    require(d.run_ready() == 0, "sealed at 3, 3 not done");
    d.all_idle(retire);
    require(d.run_ready() == 1 && freed == 2 && d.deferred_pending() == 0, "freed after 3");

    // a release run may defer more work (no iterator invalidation); it runs on the next pass
    Ring<int> e(1);
    int chain = 0;
    e.defer([&] {
        ++chain;
        e.defer([&] { ++chain; });
    });
    e.seal();
    require(e.run_ready() == 1 && chain == 1 && e.deferred_pending() == 1, "nested defer queued");
    e.seal();
    require(e.run_ready() == 1 && chain == 2, "nested defer runs next pass");
    // transfer-buffer cycling: reuse an idle spare, allocate below the cap, else wait for the oldest
    {
        struct Spare { int mem; uint64_t serial; };
        std::vector<Spare> sp;
        auto done_upto = [](uint64_t c) { return [c](uint64_t s) { return s <= c; }; };
        require(choose_spare(sp, done_upto(0)).kind == SpareChoice::allocate, "no spares: allocate");
        sp = {{1, 5}, {2, 7}};
        require(choose_spare(sp, done_upto(4)).kind == SpareChoice::allocate, "busy spares below cap: allocate");
        const auto r = choose_spare(sp, done_upto(6));
        require(r.kind == SpareChoice::reuse && r.index == 0, "spare 5 idle at 6: reuse it");
        sp.push_back({3, 6});
        const auto w = choose_spare(sp, done_upto(4));
        require(w.kind == SpareChoice::wait_oldest && w.index == 0, "cap: wait for the oldest (5)");
    }
    std::puts("nx_submit_ring_test: PASS");
    return 0;
}
