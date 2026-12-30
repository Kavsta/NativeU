// SPDX-License-Identifier: MPL-2.0
// Switch: worker.h's threads and events on Horizon. A worker gets one core, which must be in
// the process's mask and neither the core of the thread that starts it nor the graphics thread's
// (one asked for from the graphics thread can still be the game's: the words must not say so). The low priority is libnx's
// 0x3b, the game's and the graphics thread's own: an application may not ask for a lower one, so
// a low worker must be put on a core neither of them runs on (the core words' defaults, 0 and 3).
#include <malloc.h>
#include <stdlib.h>

#include <switch.h>

#include "../../../recomp/runtime/worker.h"
#include "nx_census.h"
#include "nx_wii.h"

enum { STACK_BYTES = 128 * 1024 };

struct Worker {
  Thread thread;
  const char *name;
  void (*fn)(void *);
  void *arg;
};

static void enter(void *given) {
  Worker *worker = given;
  nx_census_thread(worker->name);
  worker->fn(worker->arg);
}

Worker *worker_start(const char *name, int core, int prio, void (*fn)(void *), void *arg) {
  static const int priorities[] = {[WORKER_PRIO_AUDIO] = 0x2b, [WORKER_PRIO_MIX] = 0x2d, [WORKER_PRIO_LOW] = 0x3b};
  u64 mask = 0;
  svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
  int own = (int)svcGetCurrentProcessorNumber();
  if (core < 0 || core > 3 || !(mask >> core & 1) || core == own || core == nx_wii_planned_gx_core(mask)) {
    nx_wii_log("worker: %s can't have core %d (mask %#llx, asked from core %d)", name, core, (unsigned long long)mask, own);
    return 0;
  }
  Worker *worker = calloc(1, sizeof *worker);
  if (!worker) return 0;
  worker->name = name, worker->fn = fn, worker->arg = arg;
  Result result = threadCreate(&worker->thread, enter, worker, 0, STACK_BYTES, priorities[prio], core);
  if (R_SUCCEEDED(result)) {
    result = threadStart(&worker->thread);
    if (R_FAILED(result)) threadClose(&worker->thread);
  }
  if (R_FAILED(result)) {
    nx_wii_log("worker: no thread for %s (%#x)", name, result);
    free(worker);
    return 0;
  }
  nx_wii_log("worker: %s on core %d, priority %#x", name, core, priorities[prio]);
  return worker;
}

void worker_join(Worker *worker) {
  if (!worker) return;
  threadWaitForExit(&worker->thread);
  threadClose(&worker->thread);
  free(worker);
}

struct WorkerEvent {
  UEvent event;
};

WorkerEvent *worker_event_make(void) {
  WorkerEvent *event = calloc(1, sizeof *event);
  if (event) ueventCreate(&event->event, true);
  return event;
}
void worker_event_free(WorkerEvent *event) { free(event); }
void worker_event_signal(WorkerEvent *event) { ueventSignal(&event->event); }
void worker_event_wait(WorkerEvent *event, uint64_t nanoseconds) { waitSingle(waiterForUEvent(&event->event), nanoseconds); }
