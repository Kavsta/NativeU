// nxpark NWIIU_SUSPEND_WAIT policy tests (synthetic OSIsThreadSuspended polls, no Machine).

#include "runtime/suspend_wait.h"

#include <cstdio>
#include <cstdlib>

using nwii::runtime::SuspendWait;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

constexpr uint32_t kMain = 0x01000000, kWorkerA = 0x14753FA8, kWorkerB = 0x14754000, kOther = 0x01002000;
constexpr uint32_t kLr = 0x02BEF138;

bool poll(SuspendWait& w, uint64_t& ins, uint32_t target = kWorkerA, bool suspended = false, uint64_t step = 12,
          uint32_t caller = kMain, uint32_t lr = kLr) {
    ins += step;
    return w.on_poll(caller, target, lr, ins, suspended);
}

void parks_on_second_identical_poll() {
    SuspendWait w({2, 64, 100});
    uint64_t ins = 0;
    check(!poll(w, ins), "first poll seeds");
    check(poll(w, ins), "second identical poll parks");
    check(w.parked(kMain), "caller marked parked");
    check(w.stats().parks == 1, "park counted");
}

void change_wakes_only_its_waiters() {
    SuspendWait w({2, 64, 100});
    uint64_t a = 0, b = 0;
    poll(w, a);
    poll(w, a);  // main parked on A
    poll(w, b, kWorkerB, false, 12, kOther);
    poll(w, b, kWorkerB, false, 12, kOther);  // other parked on B
    check(w.on_change(kWorkerB).size() == 1 && w.parked(kMain) && !w.parked(kOther), "a change of B wakes B's waiter only");
    const auto woken = w.on_change(kWorkerA);
    check(woken.size() == 1 && woken[0] == kMain, "a change of A wakes main");
    check(w.on_change(kWorkerA).empty(), "no double wake");
    check(w.stats().change_wakes == 2 && w.stats().timeouts == 0, "wake counts");
}

void no_lost_wakeup_between_poll_and_change() {
    // The change happens before the caller asks again: the caller sees the new answer (no park on stale state).
    SuspendWait w({2, 64, 100});
    uint64_t ins = 0;
    poll(w, ins);
    w.on_change(kWorkerA);              // target suspended between two polls (nobody parked yet)
    check(!poll(w, ins, kWorkerA, true), "a different answer resets the streak (no park)");
    check(poll(w, ins, kWorkerA, true), "the new answer, polled twice, may park again (waiting for a resume)");
}

void timeout_counted_and_rearms() {
    SuspendWait w({2, 64, 100});
    uint64_t ins = 0;
    poll(w, ins);
    poll(w, ins);  // parked; the target never changes, the scheduler's timeout ends it
    check(poll(w, ins), "after a timeout the same poll parks again at once (streak kept)");
    check(w.stats().timeouts == 1, "timeout counted");
}

void work_or_other_target_resets() {
    SuspendWait w({2, 64, 100});
    uint64_t ins = 0;
    bool any = false;
    for (int i = 0; i < 20; ++i) any |= poll(w, ins, kWorkerA, false, 5000);
    check(!any, "polls far apart (real work between) never park");
    for (int i = 0; i < 20; ++i) any |= poll(w, ins, i % 2 ? kWorkerA : kWorkerB);
    check(!any, "a sweep over different targets never parks");
    for (int i = 0; i < 20; ++i) any |= poll(w, ins, kWorkerA, false, 12, kMain, i % 2 ? kLr : kLr + 8);
    check(!any, "alternating call sites never park");
}

void self_target_never_parks() {
    SuspendWait w({1, 64, 100});
    uint64_t ins = 0;
    bool any = false;
    for (int i = 0; i < 5; ++i) any |= poll(w, ins, kMain);
    check(!any, "a thread asking about itself never parks");
}

void release_all_wakes_and_stops() {
    SuspendWait w({2, 64, 100});
    uint64_t ins = 0, o = 0;
    poll(w, ins);
    poll(w, ins);
    poll(w, o, kWorkerB, false, 12, kOther);
    poll(w, o, kWorkerB, false, 12, kOther);
    check(w.release_all().size() == 2, "shutdown releases every parked caller");
    bool any = false;
    for (int i = 0; i < 10; ++i) any |= poll(w, ins);
    check(!any && w.released(), "nothing parks after the release");
}
}  // namespace

int main() {
    parks_on_second_identical_poll();
    change_wakes_only_its_waiters();
    no_lost_wakeup_between_poll_and_change();
    timeout_counted_and_rearms();
    work_or_other_target_resets();
    self_target_never_parks();
    release_all_wakes_and_stops();
    if (failures != 0) return EXIT_FAILURE;
    std::puts("suspend_wait_test: ok");
    return EXIT_SUCCESS;
}
