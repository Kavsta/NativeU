// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) coreinit MP task queues: the CPU job API Yoshi's Woolly World spreads its frame over the three cores
// with. A queue is an array of MPTask pointers the game owns; threads on any core call MPRunTasksFromTaskQ to take
// tasks in batches and run them, the main thread waits with MPWaitTaskQ until the queue is done.
//
// Layouts as Cafe OS has them (Cemu's coreinit_MPQueue): MPTask 0x2C bytes, MPTaskQ 0x50 bytes with per-core counter
// arrays of which only slot 1 is used. The guest spinlock at MPTaskQ +0x40 is not taken: one host mutex guards every
// queue, and a condition variable wakes MPWaitTaskQ / MPTermTaskQ at each state change (YEXP_MP_QUIET=1: only when
// one waits, after the unlock; yexp_mp_quiet.h). On this runtime every guest
// thread is a host thread, so a task runs on the guest thread that took it (guest_call), with the queue lock released.
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>

#include "../runtime.h"
#include "yexp_mp_quiet.h"
#include "../yexp/yexp_word_defaults.h"  // (base/p6) the word rule

namespace threads {
void yexp_park(std::unique_lock<std::mutex>& lk, std::condition_variable& cv, const std::function<bool()>& pred, uint32_t obj);
}

namespace {

// MPTask
constexpr uint32_t kTaskSelf = 0x00, kTaskQueue = 0x04, kTaskState = 0x08, kTaskFunc = 0x0C, kTaskData = 0x10,
                   kTaskSize = 0x14, kTaskResult = 0x18, kTaskCore = 0x1C, kTaskTime = 0x20 /* u64 */,
                   kTaskUser = 0x28, kTaskBytes = 0x2C;
// MPTaskQ
constexpr uint32_t kQSelf = 0x00, kQState = 0x04, kQCount = 0x08, kQReady = 0x0C, kQRunning = 0x10,
                   kQDone = 0x14 /* u32[3] */, kQNext = 0x20 /* u32[3] */, kQEnd = 0x2C /* u32[3] */, kQTasks = 0x38,
                   kQCapacity = 0x3C, kQLock = 0x40, kQBytes = 0x50;
constexpr uint32_t kSlot = 4;  // the core 1 element of the counter arrays: the only one used

enum : uint32_t { TASK_INIT = 1, TASK_READY = 2, TASK_RUN = 4, TASK_DONE = 8 };
enum : uint32_t { Q_INIT = 1, Q_RUN = 2, Q_STOPPING = 4, Q_STOP = 8, Q_DONE = 16 };

// the queues' lock + condition variable; YEXP_MP_QUIET=1: notify only with waiters, after the unlock (yexp_mp_quiet.h)
yexp_mp::Sync& mp_sync() {
    static yexp_mp::Sync s;
    static const bool init = [] {
        s.quiet = yexpwords::exact_one(getenv("YEXP_MP_QUIET"));  // (base/p6: default 1 in the Yoshi build)
        if (s.quiet) LOG("[yexp] YEXP_MP_QUIET=1: MP task queues notify only waiting threads, after the unlock");
        return true;
    }();
    (void)init;
    return s;
}
using Guard = yexp_mp::Guard;

bool wait_met(uint32_t state, uint32_t mask) {
    if ((mask & (Q_RUN | Q_STOP | Q_DONE)) == 0) return true;
    return (mask & state & (Q_RUN | Q_STOP | Q_DONE)) != 0;
}

// a batch finished (the lock held): counters, then STOPPING -> STOP when nothing runs and -> DONE when all are done
void finish(Guard& g, uint32_t q, uint32_t n) {
    const uint32_t running = ld32(q + kQRunning) - n, done = ld32(q + kQDone + kSlot) + n;
    st32(q + kQRunning, running);
    st32(q + kQDone + kSlot, done);
    if (ld32(q + kQState) == Q_STOPPING && running == 0) st32(q + kQState, Q_STOP);
    if (done == ld32(q + kQCount)) st32(q + kQState, Q_DONE);
    g.changed();
}

}  // namespace

// (task, func, data, size)
HLE(coreinit, MPInitTask) {
    const uint32_t t = arg(c, 0);
    memset(mem::ptr(t), 0, kTaskBytes);
    st32(t + kTaskSelf, t);
    st32(t + kTaskState, TASK_INIT);
    st32(t + kTaskFunc, arg(c, 1));
    st32(t + kTaskData, arg(c, 2));
    st32(t + kTaskSize, arg(c, 3));
    st32(t + kTaskCore, 3);  // none yet
    ret(c, 1);
}
HLE(coreinit, MPTermTask) { ret(c, 1); }
// (task, MPTaskInfo*): state, result, core, run time
HLE(coreinit, MPGetTaskInfo) {
    const uint32_t t = arg(c, 0), info = arg(c, 1);
    Guard lk(mp_sync());
    st32(info + 0x00, ld32(t + kTaskState));
    st32(info + 0x04, ld32(t + kTaskResult));
    st32(info + 0x08, ld32(t + kTaskCore));
    st32(info + 0x0C, ld32(t + kTaskTime));
    st32(info + 0x10, ld32(t + kTaskTime + 4));
    ret(c, 1);
}
HLE(coreinit, MPGetTaskUserData) { ret(c, ld32(arg(c, 0) + kTaskUser)); }
HLE(coreinit, MPSetTaskUserData) { st32(arg(c, 0) + kTaskUser, arg(c, 1)); }

// (queue, MPTask** array, capacity)
HLE(coreinit, MPInitTaskQ) {
    const uint32_t q = arg(c, 0);
    Guard lk(mp_sync());
    memset(mem::ptr(q), 0, kQBytes);
    st32(q + kQSelf, q);
    st32(q + kQState, Q_INIT);
    st32(q + kQTasks, arg(c, 1));
    st32(q + kQCapacity, arg(c, 2));
    (void)kQLock;
    lk.changed();
    ret(c, 1);
}
HLE(coreinit, MPTermTaskQ) {
    const uint32_t q = arg(c, 0);
    yexp_mp::Sync& s = mp_sync();
    yexp_mp::lock(s);
    std::unique_lock<std::mutex> lk(s.m, std::adopt_lock);
    if (ld32(q + kQState) == Q_RUN) {
        st32(q + kQState, ld32(q + kQRunning) ? Q_STOPPING : Q_STOP);
        yexp_mp::changed_locked(s);
    }
    yexp_mp::Waiter w(s);
    threads::yexp_park(lk, s.cv, [&] { return ld32(q + kQRunning) == 0; }, q);  // running tasks finish first
    ret(c, 1);
}
// (queue, task) -> queued. A queue that is done runs again with the new task.
HLE(coreinit, MPEnqueTask) {
    const uint32_t q = arg(c, 0), t = arg(c, 1);
    Guard lk(mp_sync());
    const uint32_t state = ld32(q + kQState), end = ld32(q + kQEnd + kSlot);
    if (ld32(t + kTaskState) != TASK_INIT || end >= ld32(q + kQCapacity) ||
        !(state & (Q_INIT | Q_RUN | Q_STOPPING | Q_STOP | Q_DONE))) {
        ret(c, 0);
        return;
    }
    st32(ld32(q + kQTasks) + 4 * end, t);
    st32(q + kQEnd + kSlot, end + 1);
    st32(q + kQCount, ld32(q + kQCount) + 1);
    st32(q + kQReady, ld32(q + kQReady) + 1);
    st32(t + kTaskQueue, q);
    st32(t + kTaskState, TASK_READY);
    if (state == Q_DONE) st32(q + kQState, Q_RUN);
    lk.changed();
    ret(c, 1);
}
// (queue) -> started (it was initialised or stopped)
HLE(coreinit, MPStartTaskQ) {
    const uint32_t q = arg(c, 0);
    Guard lk(mp_sync());
    const uint32_t state = ld32(q + kQState);
    if (state != Q_INIT && state != Q_STOP) { ret(c, 0); return; }
    st32(q + kQState, Q_RUN);
    lk.changed();
    ret(c, 1);
}
HLE(coreinit, MPStopTaskQ) {
    const uint32_t q = arg(c, 0);
    Guard lk(mp_sync());
    if (ld32(q + kQState) != Q_RUN) { ret(c, 0); return; }
    st32(q + kQState, ld32(q + kQRunning) ? Q_STOPPING : Q_STOP);
    lk.changed();
    ret(c, 1);
}
// (queue) -> reset: a done or stopped queue goes back to its initial state with the same tasks, all ready again
HLE(coreinit, MPResetTaskQ) {
    const uint32_t q = arg(c, 0);
    Guard lk(mp_sync());
    const uint32_t state = ld32(q + kQState);
    if (state != Q_DONE && state != Q_STOP) { ret(c, 0); return; }
    const uint32_t end = ld32(q + kQEnd + kSlot), tasks = ld32(q + kQTasks);
    st32(q + kQState, Q_INIT);
    st32(q + kQRunning, 0);
    st32(q + kQCount, end);
    st32(q + kQReady, end);
    for (uint32_t i = 0; i < 3; i++) {
        st32(q + kQDone + 4 * i, 0);
        st32(q + kQNext + 4 * i, 0);
    }
    for (uint32_t i = 0; i < end; i++) {
        const uint32_t t = ld32(tasks + 4 * i);
        st32(t + kTaskResult, 0);
        st32(t + kTaskCore, 3);
        st32(t + kTaskTime, 0);
        st32(t + kTaskTime + 4, 0);
        st32(t + kTaskState, TASK_READY);
    }
    lk.changed();
    ret(c, 1);
}
// (queue, MPTaskQInfo*): state, tasks, ready, running, done
HLE(coreinit, MPGetTaskQInfo) {
    const uint32_t q = arg(c, 0), info = arg(c, 1);
    Guard lk(mp_sync());
    st32(info + 0x00, ld32(q + kQState));
    st32(info + 0x04, ld32(q + kQCount));
    st32(info + 0x08, ld32(q + kQReady));
    st32(info + 0x0C, ld32(q + kQRunning));
    st32(info + 0x10, ld32(q + kQDone + kSlot));
    ret(c, 1);
}
// (queue) -> the next ready task (0: none or the queue does not run); the caller runs it itself
HLE(coreinit, MPDequeTask) {
    const uint32_t q = arg(c, 0);
    Guard lk(mp_sync());
    const uint32_t next = ld32(q + kQNext + kSlot);
    if (ld32(q + kQState) != Q_RUN || next == ld32(q + kQEnd + kSlot)) { ret(c, 0); return; }
    st32(q + kQNext + kSlot, next + 1);
    ret(c, ld32(ld32(q + kQTasks) + 4 * next));
}
// (queue, granularity) -> whether this call ran a task. Takes up to `granularity` tasks at a time and runs them on the
// calling thread until none is left or the queue stops.
HLE(coreinit, MPRunTasksFromTaskQ) {
    const uint32_t q = arg(c, 0), granularity = std::max<uint32_t>(arg(c, 1), 1);
    const uint32_t core = (uint32_t)std::max(threads::current_core(), 0);
    bool ran = false;
    for (;;) {
        uint32_t first, n, tasks;
        {
            Guard lk(mp_sync());
            const uint32_t state = ld32(q + kQState);
            if (state != Q_RUN) {
                ret(c, (state & Q_DONE) != 0);
                return;
            }
            const uint32_t next = ld32(q + kQNext + kSlot), end = ld32(q + kQEnd + kSlot);
            if (next == end) {
                ret(c, ran);
                return;
            }
            first = next;
            n = std::min(end - next, granularity);
            tasks = ld32(q + kQTasks);
            st32(q + kQNext + kSlot, next + n);
            st32(q + kQReady, ld32(q + kQReady) - n);
            st32(q + kQRunning, ld32(q + kQRunning) + n);
        }
        for (uint32_t i = first; i < first + n; i++) {
            const uint32_t t = ld32(tasks + 4 * i);
            st32(t + kTaskState, TASK_RUN);
            st32(t + kTaskCore, core);
            const uint64_t start = timebase::guest_now();
            const uint32_t result = guest_call(c, ld32(t + kTaskFunc), {ld32(t + kTaskData), ld32(t + kTaskSize)});
            const uint64_t took = timebase::guest_now() - start;
            st32(t + kTaskResult, result);
            st32(t + kTaskTime, (uint32_t)(took >> 32));
            st32(t + kTaskTime + 4, (uint32_t)took);
            __atomic_thread_fence(__ATOMIC_RELEASE);  // the task's results before its state
            st32(t + kTaskState, TASK_DONE);
            ran = true;
        }
        Guard lk(mp_sync());
        finish(lk, q, n);
    }
}
// (queue, states) -> TRUE once the queue is in one of the states asked for (MP_TASKQ_STATE_RUN / STOP / DONE bits)
HLE(coreinit, MPWaitTaskQ) {
    const uint32_t q = arg(c, 0), mask = arg(c, 1);
    yexp_mp::Sync& s = mp_sync();
    yexp_mp::lock(s);
    std::unique_lock<std::mutex> lk(s.m, std::adopt_lock);
    yexp_mp::Waiter w(s);
    threads::yexp_park(lk, s.cv, [&] { return wait_met(ld32(q + kQState), mask); }, q);
    ret(c, 1);
}
// (queue, states, timeout ns as u64 in r5:r6) -> TRUE if the state came, FALSE on timeout. Polled in 1 ms steps here.
HLE(coreinit, MPWaitTaskQWithTimeout) {
    const uint32_t q = arg(c, 0), mask = arg(c, 1);
    const uint64_t ns = arg64(c, 5);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::nanoseconds(ns);
    yexp_mp::Sync& s = mp_sync();
    yexp_mp::lock(s);
    std::unique_lock<std::mutex> lk(s.m, std::adopt_lock);
    yexp_mp::Waiter waiter(s);  // (counted while it polls: a change wakes it before the 1 ms step ends)
    for (;;) {
        if (wait_met(ld32(q + kQState), mask)) { ret(c, 1); return; }
        if (std::chrono::steady_clock::now() >= deadline) { ret(c, 0); return; }
        lk.unlock();
        {
            BlockingScope b;
            std::unique_lock<std::mutex> w(s.m);
            s.cv.wait_for(w, std::chrono::milliseconds(1));
        }
        lk.lock();
    }
}
