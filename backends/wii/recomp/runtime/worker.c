// The hosts' side of worker.h. The Switch has its own (platform/switch/src/nx_worker.c).
#include "worker.h"

#ifndef __SWITCH__
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

struct Worker {
  pthread_t thread;
  void (*fn)(void *);
  void *arg;
};

static void *enter(void *given) {
  Worker *worker = given;
  worker->fn(worker->arg);
  return 0;
}

Worker *worker_start(const char *name, int core, int prio, void (*fn)(void *), void *arg) {
  (void)core, (void)prio;
  Worker *worker = malloc(sizeof *worker);
  if (!worker) return 0;
  worker->fn = fn, worker->arg = arg;
  if (pthread_create(&worker->thread, 0, enter, worker)) {
    fprintf(stderr, "worker: no thread for %s\n", name);
    free(worker);
    return 0;
  }
  return worker;
}

void worker_join(Worker *worker) {
  if (!worker) return;
  pthread_join(worker->thread, 0);
  free(worker);
}

struct WorkerEvent {
  pthread_mutex_t lock;
  pthread_cond_t changed;
  int signalled;
};

WorkerEvent *worker_event_make(void) {
  WorkerEvent *event = calloc(1, sizeof *event);
  if (!event) return 0;
  pthread_mutex_init(&event->lock, 0);
  pthread_cond_init(&event->changed, 0);
  return event;
}

void worker_event_free(WorkerEvent *event) {
  if (!event) return;
  pthread_cond_destroy(&event->changed);
  pthread_mutex_destroy(&event->lock);
  free(event);
}

void worker_event_signal(WorkerEvent *event) {
  pthread_mutex_lock(&event->lock);
  event->signalled = 1;
  pthread_cond_signal(&event->changed);
  pthread_mutex_unlock(&event->lock);
}

void worker_event_wait(WorkerEvent *event, uint64_t nanoseconds) {
  struct timespec until;
  clock_gettime(CLOCK_REALTIME, &until);
  nanoseconds += (uint64_t)until.tv_nsec;
  until.tv_sec += (time_t)(nanoseconds / 1000000000u);
  until.tv_nsec = (long)(nanoseconds % 1000000000u);
  pthread_mutex_lock(&event->lock);
  while (!event->signalled && !pthread_cond_timedwait(&event->changed, &event->lock, &until)) {}
  event->signalled = 0;
  pthread_mutex_unlock(&event->lock);
}
#endif
