// fableF1 NWIIU_SCHED_PHASE (runtime/sched_phase.h), injected clock: the phase times of a round add up to the gate
// hold, line format, per-slot counters, reset; word off / unarmed thread = no clock call and no field.
#undef NDEBUG
#include "runtime/sched_phase.h"
#include "test_support.h"

#include <cstdio>
#include <string>
#include <thread>

namespace sp = nwii::runtime::schedphase;

namespace {
uint64_t g_now = 1000, g_calls = 0;
uint64_t fake_clock() {
    ++g_calls;
    return g_now;
}
void at(uint64_t ms) { g_now += ms * 1'000'000; }

uint64_t slot_ns(uint32_t s) {
    uint64_t sum = 0;
    for (const auto& v : sp::g_slots[s].ns) sum += v.load();
    return sum;
}

void test_off() {
    sp::enabled() = false;
    sp::arm(1);
    test::require(!sp::t_armed, "word off: not armed");
    sp::begin();
    sp::mark(sp::kCtlTop);
    sp::split(sp::kPick);
    { sp::Nested n(sp::kPick, sp::kCb); }
    sp::count(sp::kCtlMiss);
    test::require(g_calls == 0, "word off: no clock call");
    test::require(slot_ns(1) == 0 && sp::g_slots[1].count[sp::kCtlMiss].load() == 0, "word off: nothing counted");
    test::require(sp::take_line(1, {1, 2, 3}).empty(), "word off: no field");
    sp::enabled() = true;
    sp::arm(3);
    test::require(!sp::t_armed, "slot 3 (not a Cafe core worker) is not armed");
}

void test_rounds() {
    // A thread that never armed (cooperative loop, SDL main) stays silent with the word on.
    std::thread([] {
        const uint64_t before = g_calls;
        sp::begin();
        sp::mark(sp::kPost);
        { sp::Nested n(sp::kPick, sp::kCb); }
        test::require(g_calls == before, "unarmed thread: no clock call");
    }).join();

    sp::arm(1);
    uint64_t hold = 0;
    for (int round = 0; round < 2; ++round) {
        sp::begin();
        const uint64_t t0 = g_now;
        at(1);
        sp::mark(sp::kCtlTop);
        at(2);
        sp::mark(sp::kSleepers);
        at(3);
        sp::mark(sp::kAlarms);
        at(4);  // pick, before the callback
        {
            sp::Nested n(sp::kPick, sp::kCb);
            at(5);
        }
        at(6);  // rest of the pick
        sp::mark(sp::kPick);
        sp::count(sp::kPicks);
        sp::count(sp::kReadySum, round == 0 ? 2 : 4);
        sp::count(sp::kThreadsSum, 10);
        at(7);
        sp::mark(sp::kDispatch);
        sp::count(sp::kEndSlice);
        hold += g_now - t0;
    }
    at(100);  // slice outside the gate: not charged
    sp::begin();
    const uint64_t t0 = g_now;
    at(1);
    sp::mark(sp::kPost);
    hold += g_now - t0;
    test::require(slot_ns(1) == hold, "phase sum = total hold");
    test::require(slot_ns(0) == 0 && slot_ns(2) == 0, "only this worker's slot");
    test::require(sp::g_slots[1].n[sp::kPick].load() == 2, "a split pick is one mark per round");

    // sched hold 1 ms above the phase sum on c1; 2 frames.
    const std::string line = sp::take_line(2, {0, hold + 1'000'000, 0});
    const auto has = [&](const char* part) { test::require(line.find(part) != std::string::npos, part + (": " + line)); };
    has(" sched_phase=c0:ctl_top:0.000/0.0,");
    has(";c1:ctl_top:1.000/1.0,sleepers:2.000/1.0,alarms:3.000/1.0,pick:10.000/1.0,cb:5.000/1.0,dispatch:7.000/1.0,"
        "post:0.500/0.5,print:0.000/0.0,requeue:0.000/0.0,ctl_bot:0.000/0.0,idle_sleep:0.000/0.0,idle_round:0.000/0.0;c2:");
    has(";c1:slice:1.0,idle:0.0,pause:0.0,ctl_miss:0.0,wake_all:0.0,notify_one:0.0,repick:0.0,ready:3.0,threads:10.0;c2:");
    has(" sched_other=c0:0.000,c1:0.500,c2:0.000");
    test::require(slot_ns(1) == 0 && sp::g_slots[1].count[sp::kEndSlice].load() == 0, "take_line resets");
}
}  // namespace

int main() {
    sp::g_clock = &fake_clock;
    test_off();
    test_rounds();
    std::printf("sched_phase_test: ok\n");
    return 0;
}
