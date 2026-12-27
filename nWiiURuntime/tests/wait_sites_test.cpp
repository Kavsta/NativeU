// yoshiwaits: runtime/wait_sites.h (NWIIU_NX_WAIT_SITES). Synthetic waits, no clock: the table, the tag scopes,
// the spin vs park split, the wake matrix and the beat line.
#include "runtime/wait_sites.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "test_support.h"

namespace ws = nwii::runtime::waitsite;

namespace {

void reset_on() {
    ws::reset_for_test();
    ws::set_on(true);
}

void test_off_records_nothing() {
    ws::reset_for_test();
    ws::set_on(false);
    {
        const ws::TagScope t(ws::kGate);
        test::require(ws::current_tag() == ws::kNone, "off: a tag scope leaves the tag alone");
        ws::note(ws::kCv, 1, 5000, 0x1000);
        ws::note_spin(1, 7000);
        ws::note_signal(1, reinterpret_cast<void*>(0x40));
        ws::note_woken(2, reinterpret_cast<void*>(0x40), false);
    }
    const ws::Snapshot s = ws::snapshot();
    test::require(s.entries.empty(), "off: no table entries");
    test::require(s.wake[1][2] == 0, "off: no wake recorded");
}

void test_tags_nest_innermost_wins() {
    reset_on();
    test::require(ws::current_tag() == ws::kNone, "untagged at start");
    {
        const ws::TagScope a(ws::kIdle);
        test::require(ws::current_tag() == ws::kIdle, "outer tag");
        {
            const ws::TagScope b(ws::kGate);
            test::require(ws::current_tag() == ws::kGate, "inner tag wins (gate re-take inside an idle park)");
        }
        test::require(ws::current_tag() == ws::kIdle, "outer tag restored");
    }
    test::require(ws::current_tag() == ws::kNone, "untagged after scopes");
}

void test_sites_split_by_role_tag_kind_pc() {
    reset_on();
    {
        const ws::TagScope t(ws::kRing);
        ws::note(ws::kCv, 1, 4000, 0x1234);
        ws::note(ws::kCv, 1, 6000, 0x1234);  // same site: summed
        ws::note(ws::kCv, 2, 1000, 0x1234);  // other role: own site
    }
    ws::note(ws::kMutex, 1, 2000, 0x1234);  // untagged, other kind: own site
    ws::note(ws::kCv, 1, 3000, 0x9999);     // other pc: own site
    const ws::Snapshot s = ws::snapshot();
    test::require(s.entries.size() == 4, "four distinct sites");
    bool found = false;
    for (const auto& e : s.entries) {
        if (ws::key_role(e.key) == 1 && ws::key_tag(e.key) == ws::kRing && ws::key_kind(e.key) == ws::kCv &&
            ws::key_pc(e.key) == 0x1234) {
            found = true;
            test::require(e.n == 2 && e.ns == 10000, "same site: 2 calls, 10 us");
        }
    }
    test::require(found, "the ring site is in the table");
}

void test_spin_is_not_park() {
    reset_on();
    {
        const ws::TagScope t(ws::kGate);
        ws::note_spin(1, 30000);
        ws::note(ws::kMutex, 1, 50000, 0x10);
    }
    const ws::Snapshot s = ws::snapshot();
    ws::Snapshot zero;
    const ws::Totals t = ws::totals(zero, s);
    test::require(t.spin_ns[1] == 30000, "spin booked as CPU time of role 1");
    test::require(t.park_ns[1] == 50000, "kernel wait booked as parked time of role 1");
    test::require(t.tag_spin_ns[1][ws::kGate] == 30000 && t.tag_park_ns[1][ws::kGate] == 50000,
                  "split by tag too");
    test::require(t.sys_calls[1] == 1, "one kernel wait call");
}

void test_wake_matrix_and_timeouts() {
    reset_on();
    int obj = 0;
    ws::note_signal(2 /*render*/, &obj);
    ws::note_woken(1 /*main*/, &obj, false);
    ws::note_signal(1, &obj);
    ws::note_woken(2, &obj, false);
    ws::note_woken(2, &obj, true);  // timed out: nobody woke it
    int other = 0;
    ws::note_woken(3, &other, false);  // no signal seen on this object
    const ws::Snapshot s = ws::snapshot();
    test::require(s.wake[2][1] == 1, "render woke main once");
    test::require(s.wake[1][2] == 1, "main woke render once");
    test::require(s.timeouts[2] == 1, "render timed out once");
    test::require(s.unknown[3] == 1, "a wake with no recorded signaller is unknown, not invented");
}

void test_full_table_counts_drops() {
    reset_on();
    for (uint32_t i = 0; i < ws::kSlots + 50; ++i) ws::note(ws::kCv, 1, 100, 0x100000u + i * 4u);
    const ws::Snapshot s = ws::snapshot();
    test::require(s.entries.size() <= ws::kSlots, "never more entries than slots");
    test::require(s.dropped >= 50, "overflow counted as dropped, not lost silently");
}

void test_threads_sum_exactly() {
    reset_on();
    std::vector<std::thread> th;
    for (int t = 0; t < 4; ++t)
        th.emplace_back([t] {
            const ws::TagScope tag(ws::kMalloc);
            for (int i = 0; i < 20000; ++i) ws::note(ws::kMutex, 3, 10, 0x500 + (i & 7) * 4);
            (void)t;
        });
    for (auto& x : th) x.join();
    const ws::Snapshot s = ws::snapshot();
    uint64_t n = 0, ns = 0;
    for (const auto& e : s.entries) {
        n += e.n;
        ns += e.ns;
    }
    test::require(n == 80000 && ns == 800000, "concurrent notes: no lost update");
    test::require(s.entries.size() == 8, "8 sites, no duplicate keys under races");
}

void test_line_top_n_and_per_frame() {
    reset_on();
    {
        const ws::TagScope t(ws::kIdle);
        ws::note(ws::kCv, 1, 60'000'000, 0xABC0);  // 60 ms over 3 frames = 20000 us/f
    }
    {
        const ws::TagScope t(ws::kBaton);
        ws::note(ws::kMutex, 2, 30'000'000, 0xDEF0);
        ws::note_spin(2, 3'000'000);
    }
    int obj = 0;
    ws::note_signal(2, &obj);
    ws::note_woken(1, &obj, false);
    ws::Snapshot last;
    const std::string line = ws::take_line(last, 3, 0xA000, 4);
    std::printf("line: %s\n", line.c_str());
    test::require(line.find("main/idle/cv@+0xbc0:n=0.3,us=20000.0") != std::string::npos,
                  "top site with role/tag/kind, pc relative to the image base, per frame");
    test::require(line.find("render/baton/mutex@+0x3ef0") != std::string::npos, "second site");
    test::require(line.find("park_us=main:20000.0,render:10000.0") != std::string::npos, "parked per role");
    test::require(line.find("spin_us=render:1000.0") != std::string::npos, "spin per role");
    test::require(line.find("wake=render>main:0.3") != std::string::npos, "wake matrix per frame");
    test::require(line.find("ours_us=") != std::string::npos, "runtime-tag total present");
    const std::string again = ws::take_line(last, 3, 0xA000, 4);
    test::require(again.find("top= ") != std::string::npos || again.find("top=-") != std::string::npos,
                  "second window: deltas only (nothing new)");
}

}  // namespace

int main() {
    test_off_records_nothing();
    test_tags_nest_innermost_wins();
    test_sites_split_by_role_tag_kind_pc();
    test_spin_is_not_park();
    test_wake_matrix_and_timeouts();
    test_full_table_counts_drops();
    test_threads_sum_exactly();
    test_line_top_n_and_per_frame();
    std::printf("wait_sites_test: ok\n");
    return 0;
}
