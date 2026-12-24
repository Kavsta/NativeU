// sogpu (so_guest.h + memory_watch.h): guest CPU access to
// stream-out targets while the render thread batches stream-out. Synthetic
// data only: the target registry, the landed rule, the page watch hook, and a
// render-thread model (batching, chained GPU-resident jobs, Idle rule, flush
// request) where a guest read after sync_until_landed always sees what the
// synchronous renderer leaves in memory - including a read of a chained
// consumer's records whose producer never reached guest memory on its own.
#include "runtime/memory.h"
#include "runtime/memory_watch.h"
#include "runtime/so_batch.h"
#include "runtime/so_guest.h"
#include "test_support.h"

#include <cstdint>
#include <map>
#include <vector>

namespace {
using namespace nwii::runtime;

void test_parse() {
    test::require(!soguest::parse_sync(nullptr) && !soguest::parse_sync("") && !soguest::parse_sync("0"),
                  "unset / empty / 0 = off");
    test::require(soguest::parse_sync("1") && !soguest::parse_sync("2") && !soguest::parse_sync("1x"),
                  "only 1 = on");
}

void test_targets() {
    soguest::Targets t(4, 10);
    test::require(t.newest(0x1000, 4) == 0, "empty registry: no producer");
    t.note(0x1000, 0x100, 5, 1);
    t.note(0x2000, 0x100, 6, 1);
    test::require(t.newest(0x10FC, 4) == 5 && t.newest(0x1100, 4) == 0, "end exclusive");
    test::require(t.newest(0x0FFC, 8) == 5, "partial overlap counts");
    test::require(t.newest(0x1000, 0x1100) == 6, "newest of all overlapping ranges");
    t.note(0x1000, 0x100, 9, 2);
    test::require(t.newest(0x1000, 4) == 9 && t.size() == 2, "same range: ticket updated, no duplicate");
    t.note(0x1000, 0x100, 7, 3);
    test::require(t.newest(0x1000, 4) == 9, "an older ticket never lowers the newest producer");
    t.note(0x3000, 0x10, 10, 15);
    t.note(0x4000, 0x10, 11, 15);
    t.note(0x5000, 0x10, 12, 20);  // full: aged ranges (swap + 10 < 20) go first
    test::require(t.newest(0x1000, 4) == 0 && t.newest(0x2000, 4) == 0, "aged ranges dropped when full");
    test::require(t.newest(0x5000, 4) == 12 && t.newest(0x3000, 4) == 10, "fresh ranges kept");
    const auto* r = t.find(0x3008, 4);
    test::require(r != nullptr && r->begin == 0x3000 && r->end == 0x3010, "find returns the range");
}

void test_landed() {
    test::require(!soguest::landed(5, 4, 0), "producer not executed yet");
    test::require(soguest::landed(5, 5, 0), "executed, nothing pending");
    test::require(!soguest::landed(5, 9, 5), "its own job still pending");
    test::require(!soguest::landed(5, 9, 3), "an older pending job means this one is pending too");
    test::require(soguest::landed(5, 9, 6), "pending jobs are all newer");
}

// GuestMemory page watch: the hook runs before the access (so a landing done
// in the hook is what the access sees), for loads, stores and byte copies, on
// watched pages only.
struct Hook {
    GuestMemory* m{};
    int reads{}, writes{};
    uint32_t last{};
    bool land{}, inside{};
    static void fn(void* ctx, uint32_t a, uint32_t, uint32_t, bool write) {
        auto* h = static_cast<Hook*>(ctx);
        if (h->inside) return;  // the landing itself (render thread in the renderer)
        ++(write ? h->writes : h->reads);
        h->last = a;
        if (h->land) {
            h->land = false;
            h->inside = true;
            h->m->write32(0x20010, 0xC0FFEE00u, 0);  // the "records" land now
            h->inside = false;
        }
    }
};

void test_watch() {
    for (const auto mode : {GmemMode::fast, GmemMode::arena}) {
        GuestMemory m(mode);
        m.map(0x10000, 0x30000, {true, true, false});
        m.write32(0x20010, 0x11111111u, 0);
        m.write32(0x30010, 0x22222222u, 0);
        Hook h{&m};
        set_guest_access_watch(&Hook::fn, &h);
        test::require(m.read32(0x20010, 0) == 0x11111111u && h.reads == 0, "unwatched: no hook");
        test::require(watch_guest_pages(m, 0x20010, 8), "arena memory can watch");
        test::require(guest_page_watched(m, 0x20000) && !guest_page_watched(m, 0x21000), "whole page watched, next page not");
        h.land = true;
        test::require(m.read32(0x20010, 0) == 0xC0FFEE00u, "guest read after chained write: hook lands first");
        test::require(h.reads == 1 && h.last == 0x20010, "read hooked once");
        m.write32(0x20800, 5u, 0);
        test::require(h.writes == 1 && m.read32(0x20800, 0) == 5u, "store hooked and done");
        std::array<uint8_t, 16> buf{};
        m.read_bytes(0x20FF8, buf, 0);  // crosses into the unwatched page
        test::require(h.reads == 3, "byte copy over a watched page hooked");
        {
            const WatchQuiet quiet;  // cache-maintenance preflight
            m.validate_range(0x20000, 0x100, 0, MemoryAccess::read);
            (void)m.read32(0x20010, 0);
        }
        test::require(h.reads == 3, "nothing hooked inside a WatchQuiet scope");
        m.validate_range(0x20000, 0x100, 0, MemoryAccess::read);
        test::require(h.reads == 4, "hooked again after the scope");
        test::require(m.read32(0x30010, 0) == 0x22222222u && h.reads == 4, "other pages stay fast");
        m.write32(0x21000, 1u, 0);  // first touch of an unwatched page
        test::require(h.writes == 1, "unwatched store not hooked");
        GuestMemory fresh(mode);
        fresh.map(0x10000, 0x20000, {true, true, false});
        Hook h2{&fresh};
        set_guest_access_watch(&Hook::fn, &h2);
        test::require(watch_guest_pages(fresh, 0x22000, 4), "watch before the page is ever touched");
        fresh.write32(0x22000, 7u, 0);  // touch_page must not restore the fast bits
        test::require(h2.writes == 1 && fresh.read32(0x22000, 0) == 7u && h2.reads == 1,
                      "a page touched after watch_pages stays watched");
        // nxbest: nxspeed span bits (page p and p+1 both fast) must not survive a watch on p+1: an access that
        // starts on the page before and ends on the watched one is hooked; so is a plain access on the watched page.
        GuestMemory span(mode);
        span.map(0x10000, 0x20000, {true, true, false});
        span.write32(0x14000, 1u, 0);
        span.write32(0x15000, 2u, 0);  // both pages touched: 0x14 carries the span bits
        Hook h3{&span};
        set_guest_access_watch(&Hook::fn, &h3);
        test::require(watch_guest_pages(span, 0x15000, 4), "watch a page whose left neighbour spans into it");
        (void)span.read32(0x14FFE, 0);
        test::require(h3.reads == 1, "crossing read into a watched page hooked (span bit dropped)");
        span.write64(0x14FFC, 0, 0);
        test::require(h3.writes == 1, "crossing store into a watched page hooked");
        test::require(span.read32(0x15000, 0) == 0u && h3.reads == 2, "watched page read hooked");
        test::require(span.read32(0x14000, 0) == 1u && h3.reads == 2, "the neighbour itself stays unhooked");
    }
    GuestMemory legacy(GmemMode::legacy);
    legacy.map(0x10000, 0x1000, {true, true, false});
    test::require(!watch_guest_pages(legacy, 0x10000, 4), "paged store cannot watch (no arena)");
    set_guest_access_watch(nullptr, nullptr);
}

// Render-thread model. Commands: a stream-out job writing `value` (or, when
// chained, producer value + 1, read on the GPU side) to `address`, or a plain
// draw. The batch lands at the Idle rule (nothing queued behind, or the guest
// waits for exactly this ticket), at a guest flush request, or every
// `flush_every` jobs (a reader / cap flush). The synchronous reference writes
// each record when its command executes.
struct Cmd {
    bool so{};
    uint32_t address{};
    uint32_t value{};
    int chain_from{-1};  // index of the producer command (chained: GPU-side input)
};

struct Model {
    std::vector<Cmd> cmds;          // index = ticket - 1
    uint64_t subm{}, completed_{};
    std::map<uint32_t, uint32_t> mem;
    struct Pending { uint64_t ticket; uint32_t address; uint32_t value; };
    std::vector<Pending> batch;
    std::map<int, uint32_t> results;  // GPU-side records per command index
    uint64_t pmin{};
    bool req{};
    uint64_t waiting{};
    uint32_t flush_every{1000};
    uint32_t requests{}, flushes{};

    void submit(const Cmd& c) { cmds.push_back(c); ++subm; }
    uint64_t submitted() const { return subm; }
    void flush() {
        for (const auto& p : batch) mem[p.address] = p.value;
        batch.clear();
        pmin = 0;
        ++flushes;
    }
    void step() {  // execute command completed_ + 1
        const uint64_t t = completed_ + 1;
        const Cmd& c = cmds[t - 1];
        if (c.so) {
            const uint32_t v = c.chain_from >= 0 ? results.at(c.chain_from) + 1 : c.value;
            results[static_cast<int>(t - 1)] = v;
            if (batch.empty()) pmin = t;
            batch.push_back({t, c.address, v});
            if (batch.size() >= flush_every) flush();
        }
        if (!batch.empty() && (sobatch::flush_before_complete(true, subm, completed_, waiting) || req)) {
            req = false;
            flush();
        }
        completed_ = t;
    }
    // ops for sync_until_landed
    uint64_t completed() const { return completed_; }
    uint64_t pending_min() const { return pmin; }
    void request() { req = true; ++requests; }
    bool wait(uint64_t t) {
        waiting = t;
        while (completed_ < t) step();
        waiting = 0;
        return true;
    }
};

uint32_t sync_value(const std::vector<Cmd>& cmds, size_t upto, uint32_t address) {
    std::map<int, uint32_t> res;
    uint32_t v = 0;
    for (size_t i = 0; i < upto; ++i) {
        const auto& c = cmds[i];
        if (!c.so) continue;
        const uint32_t r = c.chain_from >= 0 ? res.at(c.chain_from) + 1 : c.value;
        res[static_cast<int>(i)] = r;
        if (c.address == address) v = r;
    }
    return v;
}

void test_sync_model() {
    // producer P (ticket 1) -> chained consumer C (ticket 2, GPU-resident input),
    // plain draws behind; the guest reads C's target right after queueing.
    for (uint32_t ahead = 0; ahead <= 3; ++ahead) {
        for (uint32_t executed = 0; executed <= 4; ++executed) {
            Model m;
            m.submit({true, 0x100, 7, -1});
            m.submit({true, 0x200, 0, 0});
            for (uint32_t i = 0; i < ahead; ++i) m.submit({false});
            m.submit({false});  // the guest keeps queueing
            while (m.completed_ < std::min<uint64_t>(executed, m.subm - 1)) m.step();
            soguest::Targets targets;
            targets.note(0x100, 4, 1, 0);
            targets.note(0x200, 4, 2, 0);
            const uint64_t t = targets.newest(0x200, 4);
            uint32_t rounds = 0;
            test::require(soguest::sync_until_landed(t, m, &rounds), "chained target lands");
            test::require(soguest::landed(t, m.completed_, m.pmin), "landed after sync");
            test::require(m.mem[0x200] == 8u && m.mem[0x200] == sync_value(m.cmds, 2, 0x200),
                          "guest read after chained write = synchronous renderer");
            test::require(m.mem[0x100] == 7u, "the producer landed with it (job order)");
            test::require(rounds < 8, "a few rounds at most");
        }
    }
    // the render thread already executed both jobs but holds them (pending,
    // nothing waits): the request makes it flush at its next completion.
    {
        Model m;
        m.submit({true, 0x100, 3, -1});
        m.submit({true, 0x200, 0, 0});
        m.submit({false});
        m.submit({false});
        m.step();
        m.step();
        test::require(m.pmin == 1 && m.mem.count(0x200) == 0, "records pending after execution");
        test::require(soguest::sync_until_landed(2, m), "lands");
        test::require(m.requests == 1 && m.completed_ == 3 && m.mem[0x200] == 4u,
                      "one request, waits for one more command only");
    }
    // nothing pending: no wait at all
    {
        Model m;
        m.submit({true, 0x100, 3, -1});
        m.step();  // Idle rule flushes (nothing queued behind)
        test::require(m.pmin == 0 && m.mem[0x100] == 3u, "idle flush");
        uint32_t rounds = 9;
        test::require(soguest::sync_until_landed(1, m, &rounds) && rounds == 0 && m.requests == 0,
                      "landed: returns at once");
    }
    // random schedules: every guest read of every target after sync equals the
    // synchronous renderer's memory at that point of the command stream.
    uint32_t seed = 12345;
    const auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    for (int run = 0; run < 400; ++run) {
        Model m;
        m.flush_every = 1 + rnd() % 6;
        soguest::Targets targets;
        std::vector<uint32_t> addrs{0x100, 0x200, 0x300, 0x400};
        for (int n = 0; n < 60; ++n) {
            const uint32_t kind = rnd() % 4;
            if (kind == 0) {
                m.submit({false});
            } else {
                Cmd c{true, addrs[rnd() % addrs.size()], rnd() & 0xFFFFu, -1};
                if (kind == 3) {  // chain from the newest stream-out command
                    for (int i = static_cast<int>(m.cmds.size()) - 1; i >= 0; --i)
                        if (m.cmds[i].so) { c.chain_from = i; break; }
                }
                m.submit(c);
                targets.note(c.address, 4, m.subm, 0);
            }
            // the render thread runs a random amount behind the guest
            const uint64_t lag = rnd() % 5;
            while (m.completed_ + lag < m.subm) m.step();
            if (rnd() % 3 == 0) {
                const uint32_t a = addrs[rnd() % addrs.size()];
                const uint64_t t = targets.newest(a, 4);
                if (t == 0) continue;
                test::require(soguest::sync_until_landed(t, m), "random: lands");
                test::require(m.mem[a] == sync_value(m.cmds, m.subm, a),
                              "random: guest sees the synchronous value");
            }
        }
    }
}
}  // namespace

int main() {
    test_parse();
    test_targets();
    test_landed();
    test_watch();
    test_sync_model();
    std::puts("so_guest_test ok");
    return 0;
}
