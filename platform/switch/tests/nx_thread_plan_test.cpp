// nxbest3: role priorities, guest priority word, boot table (nx/thread_plan.h).
#undef NDEBUG
#include "nx/thread_plan.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using namespace nwii::nx::threadplan;
    require(priorities_on(nullptr) && priorities_on("1") && !priorities_on("0"), "NWIIU_NX_PRIO default on, 0 off");
    require(role_priority(Kind::guest, true) == 0x3B && role_priority(Kind::render, true) == 0x2C &&
                role_priority(Kind::worker, true) == 0x3B && role_priority(Kind::loader, true) == 0x3C &&
                role_priority(Kind::audio, true) == 0x2B && role_priority(Kind::profiler, true) == 0x1E,
            "role priorities: guest 0x3B at boot, render 0x2C, workers 0x3B, loader 0x3C, audio 0x2B, profiler 0x1E");
    require(role_priority(Kind::audio, true) < role_priority(Kind::render, true) &&
                role_priority(Kind::render, true) < role_priority(Kind::worker, true),
            "audio above render above workers (lower number = higher priority)");
    require(role_priority(Kind::guest, false) == -1 && role_priority(Kind::render, false) == -1 &&
                role_priority(Kind::loader, false) == kLoader,
            "NWIIU_NX_PRIO=0: nothing changes but the loader step");
    require(guest_play_priority(nullptr, true) == 0x2C && guest_play_priority("", true) == 0x2C, "guest -> 0x2C by default");
    require(guest_play_priority("0", true) == -1 && guest_play_priority("off", true) == -1, "0/off keeps the guest at 0x3B");
    require(guest_play_priority("0x3A", true) == 0x3A && guest_play_priority("58", true) == 58, "hex and decimal values");
    require(guest_play_priority("0x10", true) == 0x2C && guest_play_priority("x", true) == 0x2C, "out of range -> default");
    require(guest_play_priority(nullptr, false) == -1, "priorities off: guest untouched");

    Table<4> t;
    t.put({7, Kind::guest, 0, 1, 0x3B, 0});
    t.put({9, Kind::worker, 2, 6, 0x3B, 0});
    t.put({7, Kind::guest, 0, 1, 0x2C, 0});
    for (uint64_t i = 10; i < 20; ++i) t.put({i, Kind::worker, 2, 6, 0x3B, 0});
    require(t.count == 4, "table bounded, same tid updated in place");
    std::vector<std::string> lines;
    t.format([&](const char* l) { lines.emplace_back(l); });
    require(lines.size() == 4 && lines[0].find("tid=7 role=guest core=0 mask=0x1 prio=0x2C") != std::string::npos,
            "table line carries the latest values");

    // nxcore3: plan parser, resolver, placement
    require(parse_plan(nullptr).plan == Plan::standard && parse_plan("").known && parse_plan("default").known &&
                parse_plan("0").known, "plan default forms");
    require(parse_plan("c3bg").plan == Plan::c3bg && parse_plan("c2prio").plan == Plan::c2prio, "plan names");
    require(!parse_plan("bogus").known && parse_plan("bogus").plan == Plan::standard, "unknown plan -> default, not known");
    require(park_words_on("1", nullptr) && park_words_on(nullptr, "1") && !park_words_on("0", "") && !park_words_on(nullptr, nullptr),
            "park words");
    CoreProbe ok{0xF, true}, nomask{0x7, true}, norc{0xF, false}, none{};
    require(ok.core3_usable() && !nomask.core3_usable() && !norc.core3_usable() && !none.core3_usable(), "core 3 usable needs mask and rc");
    require(resolve_plan(parse_plan("c3bg"), ok, false).applied == Plan::c3bg, "c3bg applied with core 3");
    PlanChoice r = resolve_plan(parse_plan("c3bg"), nomask, true);
    require(r.applied == Plan::standard && r.requested == Plan::c3bg, "c3bg falls back without core 3");
    require(resolve_plan(parse_plan("c2prio"), none, true).applied == Plan::c2prio, "c2prio needs no core 3");
    require(resolve_plan(parse_plan("c2prio"), ok, false).applied == Plan::standard, "c2prio refused without park words");
    require(resolve_plan(parse_plan("zzz"), ok, true).applied == Plan::standard, "unknown plan applies nothing");
    const Place base{2, 0x6, 0x3B};
    Place q = place(Plan::standard, Kind::worker, false, base);
    require(q.core == 2 && q.mask == 0x6 && q.prio == 0x3B, "default placement unchanged");
    q = place(Plan::c3bg, Kind::worker, false, base);
    require(q.core == 3 && q.mask == 0x8 && q.prio == 0x3B, "c3bg: pool worker on core 3");
    q = place(Plan::c3bg, Kind::worker, true, base);
    require(q.core == 2 && q.mask == 0x6, "c3bg: Cafe worker stays on its core");
    q = place(Plan::c3bg, Kind::loader, false, base);
    require(q.core == 3 && q.mask == 0xF, "c3bg: loaders may use all four cores");
    q = place(Plan::c3bg, Kind::audio, false, base);
    require(q.core == 3 && q.mask == 0x8 && q.prio == 0x2B, "c3bg: audio on core 3 at 0x2B");
    q = place(Plan::c3bg, Kind::profiler, false, base);
    require(q.core == 3, "c3bg: profiler on core 3");
    q = place(Plan::c3bg, Kind::render, false, {1, 0x2, 0x2C});
    require(q.core == 1 && q.mask == 0x2 && q.prio == 0x2C, "c3bg: render untouched");
    q = place(Plan::c2prio, Kind::worker, true, base);
    require(q.prio == 0x30 && q.core == 2 && q.mask == 0x6, "c2prio: Cafe worker 0x30");
    // nxresolve1: the resolve helper sits below everything on the worker core (takes idle time only)
    require(role_priority(Kind::resolve, true) == 0x3C && role_priority(Kind::resolve, false) == 0x3C &&
                role_priority(Kind::resolve, true) > role_priority(Kind::worker, true),
            "resolve 0x3C, below the workers, also with NWIIU_NX_PRIO=0");
    require(std::strcmp(kind_name(Kind::resolve), "resolve") == 0, "resolve kind name");
    q = place(Plan::c2prio, Kind::resolve, false, {2, 1u << 2, -1});
    require(q.prio == 0x31 && q.prio > kCafeWorkerCoop && q.core == 2 && q.mask == 0x4,
            "c2prio: resolve 0x31, one below the Cafe worker, worker core only");
    q = place(Plan::c3bg, Kind::resolve, false, {2, 1u << 2, -1});
    require(q.core == 2 && q.mask == 0x4 && q.prio == -1, "c3bg: resolve stays on the worker core");
    q = place(Plan::c2prio, Kind::worker, false, base);
    require(q.prio == 0x3B, "c2prio: pools stay 0x3B");
    q = place(Plan::c2prio, Kind::guest, false, {0, 1, 0x3B});
    require(q.prio == 0x3B, "c2prio: guest untouched");
    char buf[200];
    format_probe({0x7, false}, 0xFFFFFFFFFFFFFFFFull, 0xE401, buf, sizeof buf);
    require(std::strstr(buf, "allowed cores=0x7 prio=0xffffffffffffffff try core3 rc=0xe401 -> core3 unavailable") != nullptr, "probe line");
    format_choice(resolve_plan(parse_plan("c2prio"), ok, false), false, buf, sizeof buf);
    require(std::strstr(buf, "plan=default requested=c2prio park=off (needs NWIIU_YIELD_PARK_EVENT") != nullptr, "refusal line");
    std::puts("nx_thread_plan_test OK");
    return 0;
}
