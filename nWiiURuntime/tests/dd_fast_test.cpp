// ddfast (dd_fast.h): GX2DrawDone waits only for the newest queued command the
// guest could observe. Synthetic ring model: guest-visible vs not, ordering,
// callback timing, the swap fence, the word off = today's tickets, and a
// modelled guest read of a stream-out target under =2 (with the sogpu sync).
#include "runtime/dd_fast.h"
#include "runtime/render_thread.h"
#include "runtime/so_guest.h"
#include "test_support.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <atomic>
#include <chrono>
#include <map>
#include <thread>
#include <random>
#include <vector>

namespace {
using namespace nwii::runtime;

void test_parse_exempt() {
    test::require(ddfast::parse_mode(nullptr) == 0 && ddfast::parse_mode("") == 0 &&
                  ddfast::parse_mode("0") == 0 && ddfast::parse_mode("4") == 0 &&
                  ddfast::parse_mode("11") == 0 && ddfast::parse_mode("1x") == 0,
                  "unset / empty / 0 / junk = off");
    test::require(ddfast::parse_mode("1") == 1 && ddfast::parse_mode("2") == 2 && ddfast::parse_mode("3") == 3,
                  "1, 2 and 3");
    for (int r = 0; r < ddfast::kReasons; ++r) {
        test::require(!ddfast::exempt(0, r) && !ddfast::exempt(1, r), "nothing exempt at 0 and 1");
        const bool so = r == ddfast::kSo || r == ddfast::kSoRead;
        test::require(ddfast::exempt(2, r) == so, "=2 exempts exactly so + soread");
        test::require(ddfast::exempt(3, r) == so, "=3 exempts exactly so + soread (GPU-only)");
        test::require(!ddfast::exempt(3, r, true), "=3 + NWIIU_DD_SO_SYNC: nothing exempt");
        test::require(ddfast::exempt(2, r, true) == so, "DD_SO_SYNC only changes =3");
    }
}

// nxtitle NWIIU_DD_SURFACE_TRUST: parse, the trust rule, and a synthetic title
// frame (draws + a GPU-handled copy + DrawDone) where a trusted copy no longer
// makes DrawDone wait for the render thread to reach it.
void test_surface_trust_parse() {
    test::require(ddfast::parse_surface_trust(nullptr) == 0 && ddfast::parse_surface_trust("") == 0 &&
                  ddfast::parse_surface_trust("0") == 0, "unset / empty / 0 = off");
    test::require(ddfast::parse_surface_trust("1") == 1 && ddfast::parse_surface_trust("8") == 8 &&
                  ddfast::parse_surface_trust("1000000") == 1000000, "decimal streaks");
    test::require(ddfast::parse_surface_trust("on") == 0 && ddfast::parse_surface_trust("8x") == 0 &&
                  ddfast::parse_surface_trust("-1") == 0 && ddfast::parse_surface_trust("1000001") == 0 &&
                  ddfast::parse_surface_trust("99999999") == 0 && ddfast::parse_surface_trust(" 8") == 0,
                  "junk / negative / too large = off");
}

void test_surface_trust_rule() {
    test::require(!ddfast::surface_trusted(0, 1000, false), "off: never trusted");
    test::require(!ddfast::surface_trusted(8, 7, false), "streak below the bar: still a blocker");
    test::require(ddfast::surface_trusted(8, 8, false) && ddfast::surface_trusted(8, 9, false), "streak reached");
    test::require(!ddfast::surface_trusted(1, 1000, true), "a query result is always guest-visible");
    // with the predictor: a key earns trust only through consecutive handled answers
    rthread::SurfacePredictor p;
    uint32_t streak = 99;
    test::require(!p.predict_handled(5, streak) && streak == 0, "unknown key: no streak");
    for (uint32_t i = 1; i <= 3; ++i) {
        p.resolve(5, i > 1, true);
        test::require(p.predict_handled(5, streak) && streak == i, "streak counts handled answers");
    }
    test::require(!ddfast::surface_trusted(4, streak, false), "3 < 4");
    p.resolve(5, true, true);
    test::require(p.predict_handled(5, streak) && ddfast::surface_trusted(4, streak, false), "4 = trusted");
    test::require(p.resolve(5, true, false), "trusted request not handled = misprediction");
    test::require(!p.predict_handled(5, streak) && streak == 0, "misprediction resets the streak");
    p.resolve(5, false, true);
    test::require(p.predict_handled(5, streak) && streak == 1, "trust is earned again from 1");
}

// Ring model: one title frame = D draws, a GPU-handled copy at position C,
// more draws, then GX2DrawDone (mode 3). The render thread has executed `done`
// commands when DrawDone is called. Returns the ticket DrawDone waits for.
uint64_t title_frame_wait(uint32_t trust, uint32_t streak, uint64_t done) {
    ddfast::Tracker t;
    uint64_t ticket = 0;
    for (int i = 0; i < 400; ++i) ++ticket;  // draws: snapshot inputs, never noted
    ++ticket;                                 // the copy
    if (!ddfast::surface_trusted(trust, streak, false)) t.note(ddfast::kSurface, ticket);
    for (int i = 0; i < 460; ++i) ++ticket;  // more draws
    const ddfast::Plan plan = t.plan(3, ticket);
    test::require(plan.take == ticket, "mode 3 always waits for the dequeue");
    const auto o = ddfast::classify(plan, done, ticket, ticket);
    return o == ddfast::Outcome::fast || o == ddfast::Outcome::take ? done : plan.ticket;
}

void test_surface_trust_frame() {
    // render thread 100 commands behind the copy: today DrawDone waits for ticket 401
    test::require(title_frame_wait(0, 50, 301) == 401, "off: DrawDone waits for the copy to execute");
    test::require(title_frame_wait(8, 3, 301) == 401, "new key: still waits");
    test::require(title_frame_wait(8, 8, 301) == 301, "trusted: no execution wait (dequeue only)");
    test::require(title_frame_wait(8, 8, 900) == 900, "render thread ahead: identical either way");
}

void test_tracker() {
    ddfast::Tracker t;
    test::require(t.plan(1, 10).ticket == 0 && t.plan(1, 10).reason == -1, "nothing visible: no wait");
    test::require(t.plan(0, 10).ticket == 10 && t.plan(0, 0).ticket == 0, "off: everything queued");
    t.note(ddfast::kSo, 4);
    t.note(ddfast::kSurface, 7);
    t.note(ddfast::kSo, 3);  // older never lowers
    test::require(t.newest(ddfast::kSo) == 4, "newest per reason");
    auto p = t.plan(1, 10);
    test::require(p.ticket == 7 && p.reason == ddfast::kSurface, "=1: newest of all");
    t.note(ddfast::kSo, 9);
    p = t.plan(1, 10);
    test::require(p.ticket == 9 && p.reason == ddfast::kSo, "=1: stream-out counts");
    p = t.plan(2, 10);
    test::require(p.ticket == 7 && p.reason == ddfast::kSurface, "=2: stream-out exempt");
    t.note(ddfast::kSoRead, 10);
    test::require(t.plan(2, 10).ticket == 7, "=2: live reads of SO targets exempt too");
    t.note(ddfast::kLiveRead, 8);
    test::require(t.plan(2, 10).ticket == 8 && t.plan(2, 10).reason == ddfast::kLiveRead, "other live read blocks");
    test::require(t.plan(1, 5).ticket == 5, "never above the queued count");
    t.note(ddfast::kQuery, 6);
    t.reset();
    test::require(t.plan(1, 10).ticket == 0, "reset");
}

void test_classify_stats() {
    using O = ddfast::Outcome;
    test::require(ddfast::classify({5, 1}, 5, 9) == O::fast && ddfast::classify({0, -1}, 0, 9) == O::fast, "done: fast");
    test::require(ddfast::classify({5, 1}, 4, 9) == O::partial, "older ticket pending: partial");
    test::require(ddfast::classify({9, 1}, 4, 9) == O::full, "everything queued pending: full");
    ddfast::Stats s;
    s.record({5, ddfast::kSurface}, O::partial, 1000, 4);
    s.record({0, -1}, O::fast, 0, 7);
    s.record({9, -1}, O::full, 500, 0);
    test::require(s.calls == 3 && s.fast == 1 && s.partial == 1 && s.full == 1, "outcome counts");
    test::require(s.wait_ns == 1500 && s.inflight_max == 7 && s.inflight_sum == 11, "wait + in flight");
    test::require(s.block_n[ddfast::kSurface] == 1 && s.block_ns[ddfast::kSurface] == 1000 &&
                  s.full_n == 1 && s.full_ns == 500, "blocker attribution");
}

// ---- ring model -----------------------------------------------------------
struct Cmd {
    int reason;  // -1 plain (snapshotted draw), -2 swap, else ddfast::Reason
};
struct Model {
    std::vector<Cmd> cmds;     // ticket = index + 1
    uint64_t completed{};
    uint64_t taken{};  // ddcemu: dequeued by the render thread (>= completed)
    ddfast::Tracker tracker;
    int mode{};
    bool so_sync{};
    bool pipe{};  // nxsync NWIIU_DD_PIPE
    uint64_t submitted() const { return cmds.size(); }
    uint64_t queue(int reason) {
        cmds.push_back({reason});
        if (reason >= 0) tracker.note(reason, submitted());
        return submitted();
    }
    void render(uint64_t n) {
        completed = std::min<uint64_t>(submitted(), completed + n);
        taken = std::max(taken, completed);
    }
    // render thread dequeues the next command (executes it later)
    void take_next() { taken = std::min<uint64_t>(submitted(), std::max(taken, completed) + 1); }
    // GX2DrawDone: returns the ticket waited for (0 = no wait needed)
    uint64_t draw_done(ddfast::Stats* st = nullptr) {
        const auto plan = tracker.plan(mode, submitted(), so_sync, pipe);
        const auto out = ddfast::classify(plan, completed, submitted(), taken);
        uint64_t waited = 0;
        if (out != ddfast::Outcome::fast) {
            if (completed < plan.ticket) { waited = plan.ticket; completed = plan.ticket; }
            taken = std::max({taken, completed, plan.take});  // render thread dequeues up to `take`
        }
        if (st) st->record(plan, out, 0, submitted() - completed);
        return waited;
    }
    void swap() { queue(-2); completed = submitted(); taken = completed; }  // swap fence: drain everything
    // gx2async NWIIU_DD_SWAP: wait for the previous swap + guest-visible commands, then queue the swap
    uint64_t prev_swap{};
    uint64_t swap_async() {
        const auto plan = tracker.plan(mode, submitted(), so_sync, pipe);
        const uint64_t t = ddfast::swap_ticket(plan, prev_swap, submitted());
        if (completed < t) completed = t;
        taken = std::max(taken, completed);
        queue(-2);
        prev_swap = submitted();
        return t;
    }
    size_t swaps_pending() const {
        size_t n = 0;
        for (size_t i = completed; i < cmds.size(); ++i) n += cmds[i].reason == -2;
        return n;
    }
    bool visible_done(int m) const {
        for (size_t i = 0; i < cmds.size(); ++i) {
            const int r = cmds[i].reason;
            if (r < 0 || ddfast::exempt(m, r, so_sync)) continue;
            if (i + 1 > completed) return false;
        }
        return true;
    }
};

void test_random_schedules() {
    std::mt19937 rng(12345);
    for (int mode = 0; mode <= 3; ++mode) {
        uint64_t partial_seen = 0, skipped_so = 0;
        for (int iter = 0; iter < 300; ++iter) {
            Model m;
            m.mode = mode;
            for (int step = 0; step < 200; ++step) {
                const int dice = static_cast<int>(rng() % 100);
                if (dice < 45) m.queue(-1);
                else if (dice < 60) m.queue(ddfast::kSo);
                else if (dice < 65) m.queue(ddfast::kSoRead);
                else if (dice < 70) m.queue(ddfast::kSurface);
                else if (dice < 72) m.queue(ddfast::kQuery);
                else if (dice < 74) m.queue(ddfast::kLiveRead);
                else if (dice < 80) m.render(rng() % 4);
                else if (dice < 85) m.take_next();
                else if (dice < 97) {
                    const uint64_t before = m.completed;
                    const uint64_t waited = m.draw_done();
                    test::require(m.visible_done(mode), "every guest-visible command done at DrawDone return");
                    test::require(m.completed >= before && waited <= m.submitted(), "monotonic, never past queue");
                    if (mode == 0) test::require(m.completed == m.submitted(), "off: today's rule drains everything");
                    if (mode == 3) test::require(m.taken == m.submitted(), "=3: everything queued is dequeued at return");
                    test::require(m.taken >= m.completed, "taken >= completed");
                    if (mode > 0 && m.completed < m.submitted()) ++partial_seen;
                    if (mode >= 2 && m.completed < m.submitted()) {
                        for (size_t i = m.completed; i < m.cmds.size(); ++i)
                            if (m.cmds[i].reason == ddfast::kSo) { ++skipped_so; break; }
                    }
                    // callback timing: signal_guest_event(1) fires now; same invariant as the return
                    test::require(m.visible_done(mode), "callback sees every guest-visible command done");
                } else {
                    m.swap();
                    test::require(m.completed == m.submitted(), "swap always drains");
                    test::require(m.visible_done(0), "after a swap nothing is pending, whatever the mode");
                }
            }
        }
        if (mode == 0) test::require(partial_seen == 0, "off never leaves work in flight");
        if (mode >= 1) test::require(partial_seen > 0, "word on: some DrawDones return with work in flight");
        if (mode >= 2) test::require(skipped_so > 0, "=2/=3 return with stream-out writes still queued");
    }
}

void test_off_equals_today() {
    // word off: wait ticket == commands submitted at the call, for any history
    std::mt19937 rng(7);
    for (int iter = 0; iter < 200; ++iter) {
        ddfast::Tracker t;
        uint64_t n = 0;
        for (int i = 0; i < 50; ++i) {
            ++n;
            if (rng() % 3 == 0) t.note(static_cast<int>(rng() % ddfast::kReasons), n);
            test::require(t.plan(0, n).ticket == n, "mode 0 waits for everything queued");
        }
    }
}

void test_plain_draws_never_block() {
    // a frame of snapshotted draws only: DrawDone never waits, in either mode
    for (int mode = 1; mode <= 2; ++mode) {
        Model m;
        m.mode = mode;
        for (int i = 0; i < 100; ++i) m.queue(-1);
        test::require(m.draw_done() == 0 && m.completed == 0, "plain draws: no wait at all");
        m.queue(ddfast::kSurface);
        for (int i = 0; i < 10; ++i) m.queue(-1);
        test::require(m.draw_done() == 101 && m.completed == 101, "waits up to the surface op, not past it");
    }
}

// ---- guest read of a stream-out target under =2 with the sogpu sync ---------
// Render model: stream-out records land at a flush (batched); the Idle rule
// flushes when the guest waits for exactly that command, the ring is empty,
// or the guest asked (request).
struct SoWorld {
    uint64_t submitted{}, completed{}, waiting{};
    std::map<uint64_t, int> pending;  // ticket -> record value (not landed)
    int landed_value{};               // what guest memory holds
    bool flush_req{};
    void queue_so(int value) { pending[++submitted] = value; }
    void queue_plain() { ++submitted; }
    void complete_next() {
        ++completed;
        if (submitted <= completed || waiting == completed || flush_req) { flush(); flush_req = false; }
    }
    void flush() {
        for (auto& [t, v] : pending) landed_value = v;
        pending.clear();
    }
    void wait_for(uint64_t ticket) {
        while (completed < ticket) { waiting = completed + 1; complete_next(); waiting = 0; }
    }
};

void test_guest_read_under_mode2() {
    std::mt19937 rng(99);
    uint64_t reads_pending = 0, reads = 0;
    for (int iter = 0; iter < 400; ++iter) {
        SoWorld w;
        ddfast::Tracker tr;
        soguest::Targets targets;
        int sync_value = 0;  // what the synchronous renderer leaves in memory
        for (int step = 0; step < 120; ++step) {
            const int dice = static_cast<int>(rng() % 100);
            if (dice < 30) {
                const int v = step + 1;
                w.queue_so(v);
                sync_value = v;
                targets.note(0x1000, 0x100, w.submitted, 1);
                tr.note(ddfast::kSo, w.submitted);
            } else if (dice < 55) {
                w.queue_plain();
            } else if (dice < 75) {
                if (w.completed < w.submitted) w.complete_next();
            } else if (dice < 90) {
                // GX2DrawDone under =2: stream-out exempt, so it may return with records unlanded
                w.wait_for(tr.plan(2, w.submitted).ticket);
            } else {
                // guest CPU read of the target: the page watch waits for the landing
                const uint64_t t = targets.newest(0x1000, 4);
                ++reads;
                if (t != 0 && !soguest::landed(t, w.completed, w.pending.empty() ? 0 : w.pending.begin()->first)) {
                    ++reads_pending;
                    struct Ops {
                        SoWorld* w;
                        uint64_t completed() { return w->completed; }
                        uint64_t submitted() { return w->submitted; }
                        uint64_t pending_min() { return w->pending.empty() ? 0 : w->pending.begin()->first; }
                        void request() { w->flush_req = true; if (w->completed >= w->submitted) w->flush(); }
                        bool wait(uint64_t ticket) { w->wait_for(ticket); return true; }
                    } ops{&w};
                    test::require(soguest::sync_until_landed(t, ops), "sync lands the records");
                }
                test::require(sync_value == 0 || w.landed_value == sync_value,
                              "guest read sees the synchronous renderer's value under =2 + guest sync");
            }
        }
    }
    test::require(reads_pending > 0 && reads > reads_pending, "the model exercises both pending and landed reads");
}

// Without the sync a =2 DrawDone can leave the guest reading stale records:
// this is why =2 is refused without NWIIU_SO_GUEST_SYNC.
void test_mode2_without_sync_is_unsafe() {
    SoWorld w;
    ddfast::Tracker tr;
    w.queue_so(5);
    tr.note(ddfast::kSo, w.submitted);
    w.queue_plain();
    w.wait_for(tr.plan(2, w.submitted).ticket);  // nothing visible: returns at once
    test::require(w.landed_value == 0, "records not landed after a =2 DrawDone");
    w.wait_for(tr.plan(1, w.submitted).ticket);  // =1 waits for the SO command
    test::require(w.landed_value == 5, "=1 waits for the stream-out command, records landed");
}
// ---- ddcemu =3 ---------------------------------------------------------------
void test_mode3_plan() {
    ddfast::Tracker t;
    auto p = t.plan(3, 10);
    test::require(p.ticket == 0 && p.reason == -1 && p.take == 10, "=3 nothing visible: dequeue-only wait for all 10");
    test::require(t.plan(1, 10).take == 0 && t.plan(2, 10).take == 0 && t.plan(0, 10).take == 0,
                  "only =3 waits for the dequeue");
    t.note(ddfast::kSo, 9);
    t.note(ddfast::kSoRead, 8);
    p = t.plan(3, 10);
    test::require(p.ticket == 0 && p.take == 10, "=3: stream-out is GPU-only (no execution wait)");
    p = t.plan(3, 10, true);
    test::require(p.ticket == 9 && p.reason == ddfast::kSo, "=3 + DD_SO_SYNC: stream-out waits for execution");
    // each blocking kind waits for execution
    const int kinds[] = {ddfast::kSurface, ddfast::kQuery, ddfast::kLiveRead};
    for (int k : kinds) {
        ddfast::Tracker u;
        u.note(ddfast::kSo, 9);
        u.note(k, 6);
        p = u.plan(3, 10);
        test::require(p.ticket == 6 && p.reason == k && p.take == 10, "=3: surface/query/liveread wait for execution");
    }
    using O = ddfast::Outcome;
    test::require(ddfast::classify({0, -1, 10}, 3, 10, 10) == O::fast, "all dequeued: fast");
    test::require(ddfast::classify({0, -1, 10}, 3, 10, 9) == O::take, "one not dequeued: take");
    test::require(ddfast::classify({0, -1, 10}, 10, 10, 0) == O::fast, "completed counts as taken");
    test::require(ddfast::classify({6, ddfast::kSurface, 10}, 5, 10, 10) == O::partial, "visible pending: partial");
    test::require(ddfast::classify({6, ddfast::kSurface, 10}, 6, 10, 7) == O::take, "visible done, rest not dequeued");
    ddfast::Stats s;
    s.record({0, -1, 10}, O::take, 300, 9, 300);
    s.record({6, ddfast::kSurface, 10}, O::partial, 1000, 4, 200);
    test::require(s.take == 1 && s.partial == 1 && s.take_ns == 500 && s.wait_ns == 1300, "=3 take counts");
    test::require(s.full_n == 0 && s.block_n[ddfast::kSurface] == 1 && s.block_ns[ddfast::kSurface] == 800,
                  "execution part attributed to the blocker, dequeue part to take");
}

// Real Ring: wait_taken returns once the consumer took the command, before it
// completes; it never publishes waiting_ticket (SO_BATCH Idle rule untouched).
void test_ring_take() {
    rthread::Ring<int> ring(8, 0);
    for (int i = 0; i < 3; ++i) { ring.begin() = i; ring.commit(); }
    test::require(ring.taken() == 0, "nothing taken yet");
    test::require(ring.peek() != nullptr, "peek");
    ring.take();
    ring.take();  // idempotent for the same command
    test::require(ring.taken() == 1 && ring.completed() == 0, "take = dequeued, not completed");
    test::require(ring.wait_taken(1), "already taken: no wait");
    ring.complete();
    ring.complete();  // complete without take still counts as taken
    test::require(ring.taken() == 2, "completed counts as taken");

    // threaded: guest waits for the dequeue of ticket 3 while the consumer is
    // still executing it (completion held back until the guest returned)
    std::atomic<bool> guest_back{false}, saw_waiting{false};
    std::thread consumer([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        test::require(ring.peek() != nullptr, "third command queued");
        if (ring.waiting_ticket() != 0) saw_waiting = true;
        ring.take();
        for (int i = 0; i < 2000 && !guest_back.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        test::require(guest_back.load(), "guest returned while the command was still executing");
        ring.complete();
    });
    test::require(ring.wait_taken(3), "wait_taken");
    test::require(ring.completed() == 2, "returned before the command completed");
    guest_back = true;
    consumer.join();
    test::require(!saw_waiting.load(), "wait_taken does not publish waiting_ticket");
    test::require(ring.completed() == 3 && ring.taken() == 3, "then completed in order");

    // ordering: a later DrawDone never returns before earlier commands are taken
    rthread::Ring<int> r2(64, 0);
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> max_seen{0};
    std::thread c2([&] {
        while (!stop.load()) {
            if (r2.peek() == nullptr) { std::this_thread::yield(); continue; }
            r2.take();
            r2.complete();
        }
    });
    for (int i = 0; i < 2000; ++i) {
        r2.begin() = i;
        const uint64_t t = r2.commit();
        if (i % 7 == 0) {
            test::require(r2.wait_taken(t), "wait_taken ok");
            test::require(r2.taken() >= t, "everything queued before the call is dequeued at return");
            max_seen = t;
        }
    }
    test::require(r2.drain(), "drain");
    stop = true;
    c2.join();
    test::require(max_seen.load() > 0, "ordering loop ran");

    // a failed ring wakes a parked wait_taken
    rthread::Ring<int> r3(4, 0);
    r3.begin() = 1;
    r3.commit();
    std::thread f([&] { std::this_thread::sleep_for(std::chrono::milliseconds(10)); r3.fail(); });
    test::require(!r3.wait_taken(1), "fail() wakes wait_taken with false");
    f.join();
}

// =3 vs the yoshidraw Idle flush: the guest waiting for the dequeue never makes
// the render thread flush a pending stream-out batch early.
void test_mode3_no_idle_flush() {
    SoWorld w;
    ddfast::Tracker tr;
    w.queue_so(5);
    tr.note(ddfast::kSo, w.submitted);
    w.queue_plain();
    const auto plan = tr.plan(3, w.submitted);
    test::require(plan.ticket == 0, "=3 no execution wait for stream-out");
    w.wait_for(plan.ticket);  // no-op
    test::require(w.waiting == 0 && w.landed_value == 0, "no waiting ticket published, batch not forced");
    w.complete_next();
    w.complete_next();  // ring empty -> Idle flush lands the records
    test::require(w.landed_value == 5, "records land at the render thread's own pace");
}
// GX2WaitTimeStamp(last submitted) (upstream 4fc67197) fences through the
// same DrawDone path: at every mode it must leave the ring in the same state as
// GX2DrawDone for the same history (one fence, one rule).
void test_timestamp_same_fence() {
    std::mt19937 rng(4242);
    for (int mode = 0; mode <= 3; ++mode) {
        for (int iter = 0; iter < 200; ++iter) {
            Model a, b;
            a.mode = b.mode = mode;
            for (int i = 0; i < 40; ++i) {
                const int r = static_cast<int>(rng() % 7) - 1;  // -1 plain, else a reason
                const int q = r >= ddfast::kReasons ? -1 : r;
                a.queue(q);
                b.queue(q);
                if (rng() % 3 == 0) { const auto n = rng() % 3; a.render(n); b.render(n); }
            }
            a.draw_done();  // GX2DrawDone
            b.draw_done();  // GX2WaitTimeStamp(submitted): same live_frame_fence call
            test::require(a.completed == b.completed && a.taken == b.taken, "timestamp wait == DrawDone");
            if (mode == 3) test::require(b.taken == b.submitted(), "=3: timestamp retires once dequeued");
        }
    }
}
// gx2async NWIIU_DD_SWAP: the swap fence keeps at most one frame in flight,
// still finishes every guest-visible command, and never waits past `now`.
void test_dd_swap() {
    test::require(ddfast::parse_swap("1") && !ddfast::parse_swap("0") && !ddfast::parse_swap(nullptr) &&
                      !ddfast::parse_swap("") && !ddfast::parse_swap("11"), "DD_SWAP parse");
    ddfast::Plan p{5, ddfast::kSurface, 9};
    test::require(ddfast::swap_ticket(p, 3, 9) == 5 && ddfast::swap_ticket(p, 7, 9) == 7 &&
                      ddfast::swap_ticket(p, 12, 9) == 9, "max(visible, previous swap), capped at now");
    // plain snapshotted frames: the first swap waits for nothing, the next for the first frame only
    {
        Model m;
        m.mode = 3;
        for (int i = 0; i < 10; ++i) m.queue(-1);
        test::require(m.swap_async() == 0 && m.completed == 0, "frame 1: swap returns at once");
        for (int i = 0; i < 10; ++i) m.queue(-1);
        test::require(m.swap_async() == 11 && m.completed == 11, "frame 2 waits for frame 1 incl. its swap");
        test::require(m.swaps_pending() == 1, "one frame in flight");
    }
    std::mt19937 rng(2212);
    uint64_t overlapped = 0;
    for (int iter = 0; iter < 300; ++iter) {
        Model m;
        m.mode = 3;
        m.so_sync = iter % 5 == 0;
        for (int step = 0; step < 300; ++step) {
            const int dice = static_cast<int>(rng() % 100);
            if (dice < 50) m.queue(-1);
            else if (dice < 60) m.queue(ddfast::kSo);
            else if (dice < 64) m.queue(ddfast::kSurface);
            else if (dice < 66) m.queue(ddfast::kQuery);
            else if (dice < 68) m.queue(ddfast::kLiveRead);
            else if (dice < 78) m.render(rng() % 6);
            else if (dice < 85) m.draw_done();
            else {
                const uint64_t before_prev = m.prev_swap;
                const uint64_t now = m.submitted();
                const uint64_t t = m.swap_async();
                test::require(t <= now, "never waits for its own or later commands");
                test::require(m.completed >= std::min(before_prev, now), "previous frame done");
                test::require(m.visible_done(3), "every guest-visible command done at swap return");
                test::require(m.swaps_pending() <= 1, "at most one frame in flight");
                if (m.completed < now) ++overlapped;
            }
        }
    }
    test::require(overlapped > 0, "some swaps return with the frame still rendering");
}
}  // namespace

// nxsync NWIIU_DD_PIPE: DrawDone never waits for the dequeue, only for
// guest-visible commands; the swap keeps at most one frame in flight.
void test_dd_pipe_plan() {
    test::require(ddfast::parse_pipe("1") && !ddfast::parse_pipe("0") && !ddfast::parse_pipe(nullptr) &&
                      !ddfast::parse_pipe("") && !ddfast::parse_pipe("10"), "DD_PIPE parse");
    ddfast::Tracker t;
    auto p = t.plan(3, 10, false, true);
    test::require(p.ticket == 0 && p.reason == -1 && p.take == 0, "pipe, nothing visible: no wait at all");
    test::require(ddfast::classify(p, 0, 10, 0) == ddfast::Outcome::fast, "pipe: nothing dequeued is still fast");
    test::require(t.plan(1, 10, false, true).take == 0 && t.plan(0, 10, false, true).ticket == 10,
                  "pipe changes nothing below =3 (mode 0 still drains)");
    t.note(ddfast::kSo, 9);
    test::require(t.plan(3, 10, false, true).ticket == 0, "pipe: stream-out stays GPU-only");
    test::require(t.plan(3, 10, true, true).ticket == 9, "pipe + DD_SO_SYNC: stream-out waits for execution");
    const int kinds[] = {ddfast::kSurface, ddfast::kQuery, ddfast::kLiveRead};
    for (int k : kinds) {
        ddfast::Tracker u;
        u.note(k, 6);
        p = u.plan(3, 10, false, true);
        test::require(p.ticket == 6 && p.reason == k && p.take == 0, "pipe: visible kinds still wait for execution");
        test::require(ddfast::classify(p, 5, 10, 10) == ddfast::Outcome::partial, "pending visible: partial");
        test::require(ddfast::classify(p, 6, 10, 6) == ddfast::Outcome::fast, "visible done: fast, rest in flight");
    }
}

void test_dd_pipe_random() {
    std::mt19937 rng(2312);
    uint64_t dd_inflight = 0, swap_overlap = 0;
    for (int iter = 0; iter < 400; ++iter) {
        Model m;
        m.mode = 3;
        m.pipe = true;
        m.so_sync = iter % 7 == 0;
        for (int step = 0; step < 300; ++step) {
            const int dice = static_cast<int>(rng() % 100);
            if (dice < 50) m.queue(-1);
            else if (dice < 58) m.queue(ddfast::kSo);
            else if (dice < 62) m.queue(ddfast::kSurface);
            else if (dice < 64) m.queue(ddfast::kQuery);
            else if (dice < 66) m.queue(ddfast::kLiveRead);
            else if (dice < 76) m.render(rng() % 6);
            else if (dice < 79) m.take_next();
            else if (dice < 90) {
                const uint64_t taken_before = m.taken, done_before = m.completed;
                m.draw_done();
                test::require(m.visible_done(3), "pipe: every guest-visible command done at DrawDone return");
                test::require(m.taken == std::max(taken_before, m.completed), "pipe: no dequeue forced beyond execution");
                test::require(m.completed >= done_before, "monotonic");
                if (m.completed < m.submitted()) ++dd_inflight;
            } else {
                const uint64_t prev = m.prev_swap, now = m.submitted();
                m.swap_async();
                test::require(m.completed >= std::min(prev, now), "pipe swap: previous frame done");
                test::require(m.visible_done(3), "pipe swap: guest-visible done");
                test::require(m.swaps_pending() <= 1, "pipe: at most one frame in flight");
                if (m.completed < now) ++swap_overlap;
            }
        }
    }
    test::require(dd_inflight > 0 && swap_overlap > 0, "pipe: DrawDone and swap return with work in flight");
}

// Timeline model (synthetic Switch-like frames): the guest builds a frame for
// G ms with K draws, calls GX2DrawDone at its end (the one non-fast call per
// frame on hw22), then swaps; the render thread needs R ms per frame and
// executes in order. Readback frames queue a guest-visible surface op the
// guest reads after the DrawDone (that DrawDone drains in both modes).
// Checks: <= 1 frame in flight at every swap return, pipe never slower,
// steady pipe frame ~ max(G, R) vs =3 ~ G + render tail.
struct TimelineResult { double total_ms{}; double max_frames_in_flight{}; };
TimelineResult timeline(bool pipe, const std::vector<double>& G, const std::vector<double>& R,
                        const std::vector<bool>& readback) {
    // Render thread executes frame f's commands in [rs[f], re[f]]; commands
    // inside a frame finish linearly; the guest clock advances by waits.
    TimelineResult out;
    double guest = 0, render_free = 0;
    std::vector<double> frame_end(G.size(), 0);
    for (size_t f = 0; f < G.size(); ++f) {
        const double start = guest;
        guest += G[f];  // record everything (commands arrive spread over G; render can start at `start`)
        // render: starts when free and when the frame's first command exists; cannot finish
        // before the guest queued the last command
        const double rs = std::max(render_free, start);
        const double re = std::max(rs + R[f], guest);
        // GX2DrawDone at the end of the frame
        if (readback[f]) {
            // the surface op is the last command before DrawDone: executed only at re
            guest = std::max(guest, re);  // (readback correctness itself: test_dd_pipe_threads)
        } else if (!pipe) {
            guest = std::max(guest, re);  // =3: wait until everything is dequeued (~ executed, inflight 1)
        }
        // swap: =3 drains (already empty); pipe waits for the previous frame's swap executed
        if (pipe) {
            if (f > 0) guest = std::max(guest, frame_end[f - 1]);
        } else {
            guest = std::max(guest, re);
        }
        frame_end[f] = re;
        render_free = re;
        // frames still rendering when this swap returns (frame f counts once queued)
        double in_flight = 0;
        for (size_t k = 0; k <= f; ++k) in_flight += frame_end[k] > guest ? 1 : 0;
        out.max_frames_in_flight = std::max(out.max_frames_in_flight, in_flight);
    }
    out.total_ms = std::max(guest, render_free);
    return out;
}

void test_dd_pipe_timeline() {
    // hub-like (hw22 3900 row): guest ~110 ms, render ~100 ms busy; render lags at the DrawDone
    const size_t n = 60;
    std::vector<double> G(n, 110), R(n, 100);
    std::vector<bool> rb(n, false);
    // render cannot start before ~20 % of the guest frame is queued: model a 20 ms tail
    // by making render 130 ms in alternate frames (load bumps) and readbacks every 10th
    for (size_t i = 0; i < n; ++i) { if (i % 3 == 0) R[i] = 130; if (i % 10 == 9) rb[i] = true; }
    const auto base = timeline(false, G, R, rb), pipe = timeline(true, G, R, rb);
    test::require(pipe.max_frames_in_flight <= 1.0, "pipe: at most one frame in flight at a swap return");
    test::require(pipe.total_ms < base.total_ms, "pipe: faster than =3 when render and guest are close");
    double sum_max = 0;
    for (size_t i = 0; i < n; ++i) sum_max += std::max(G[i], R[i]);
    test::require(pipe.total_ms <= sum_max * 1.15 + 130, "pipe: frame time ~ max(guest, render) + readback drains");
    // render-bound and guest-bound extremes: pipe never slower
    std::mt19937 rng(9);
    for (int it = 0; it < 200; ++it) {
        std::vector<double> g(40), r(40);
        std::vector<bool> b(40);
        for (size_t i = 0; i < 40; ++i) {
            g[i] = 5 + rng() % 200;
            r[i] = 5 + rng() % 200;
            b[i] = rng() % 6 == 0;
        }
        const auto a = timeline(false, g, r, b), p = timeline(true, g, r, b);
        test::require(p.total_ms <= a.total_ms + 1e-9, "random: pipe never slower in the model");
        test::require(p.max_frames_in_flight <= 1.0, "random: bounded frames in flight");
    }
}

// Real Ring + threads: the render thread executes commands with random cost;
// readback commands write a value the guest reads right after DrawDone (pipe
// plan). Each swap checks that the previous frame finished.
void test_dd_pipe_threads() {
    struct C { int kind; uint32_t value; };  // kind 0 plain, 1 readback, 2 swap
    rthread::Ring<C> ring(256, 50);
    std::vector<std::atomic<uint32_t>> landed(4096);
    for (auto& v : landed) v.store(0);
    std::atomic<bool> stop{false};
    std::thread render([&] {
        std::mt19937 r(77);
        for (;;) {
            C* c = ring.peek();
            if (c == nullptr) {
                if (stop.load()) break;
                std::this_thread::yield();
                continue;
            }
            ring.take();
            if (r() % 16 == 0) std::this_thread::sleep_for(std::chrono::microseconds(r() % 200));
            if (c->kind == 1) landed[c->value].store(c->value + 1, std::memory_order_release);
            ring.complete();
        }
    });
    ddfast::Tracker tr;
    std::mt19937 g(5);
    uint64_t prev_swap = 0, overlapped = 0, readbacks = 0;
    uint32_t next_value = 0;
    for (int frame = 0; frame < 300; ++frame) {
        std::vector<uint32_t> mine;
        const int draws = 5 + static_cast<int>(g() % 40);
        for (int d = 0; d < draws; ++d) {
            const bool rb = g() % 25 == 0 && next_value < landed.size();
            C& c = ring.begin();
            c = {rb ? 1 : 0, rb ? next_value : 0};
            const uint64_t t = ring.commit();
            if (rb) { tr.note(ddfast::kSurface, t); mine.push_back(next_value++); }
        }
        // GX2DrawDone (pipe)
        const auto plan = tr.plan(3, ring.submitted(), false, true);
        test::require(plan.take == 0, "pipe plan never asks for the dequeue");
        if (ring.completed() < plan.ticket) test::require(ring.wait(plan.ticket), "wait");
        for (uint32_t v : mine) {
            test::require(landed[v].load(std::memory_order_acquire) == v + 1, "readback landed before the guest reads it");
            ++readbacks;
        }
        // swap (DD_SWAP rule)
        const uint64_t now = ring.submitted();
        const uint64_t t = ddfast::swap_ticket(tr.plan(3, now, false, true), prev_swap, now);
        if (ring.completed() < t) test::require(ring.wait(t), "swap wait");
        test::require(ring.completed() >= std::min(prev_swap, now), "previous frame executed at swap return");
        if (ring.completed() < now) ++overlapped;
        C& s = ring.begin();
        s = {2, 0};
        prev_swap = ring.commit();
    }
    test::require(ring.drain(), "drain");
    stop = true;
    render.join();
    test::require(readbacks > 0, "readbacks exercised");
    std::printf("dd_pipe_threads: overlapped swaps %llu/300 readbacks %llu\n",
                static_cast<unsigned long long>(overlapped), static_cast<unsigned long long>(readbacks));
}

int main() {
    test_parse_exempt();
    test_surface_trust_parse();
    test_surface_trust_rule();
    test_surface_trust_frame();
    test_tracker();
    test_classify_stats();
    test_random_schedules();
    test_off_equals_today();
    test_plain_draws_never_block();
    test_guest_read_under_mode2();
    test_mode2_without_sync_is_unsafe();
    test_mode3_plan();
    test_ring_take();
    test_mode3_no_idle_flush();
    test_timestamp_same_fence();
    test_dd_swap();
    test_dd_pipe_plan();
    test_dd_pipe_random();
    test_dd_pipe_timeline();
    test_dd_pipe_threads();
    std::puts("dd_fast_test ok");
    return 0;
}
