// Threads beside the game's, and the two things they are fed with: a queue one thread writes
// and one other reads, and a sleep that only costs the writer something while the reader is
// asleep. Hosts use pthreads (worker.c); the Switch a libnx thread on a core of its own
// (platform/switch/src/nx_worker.c).
#pragma once
#include <stdatomic.h>
#include <stdint.h>

// Below the sound output and the voice mix; never above the thread that draws.
enum { WORKER_PRIO_AUDIO, WORKER_PRIO_MIX, WORKER_PRIO_LOW };

typedef struct Worker Worker;
// Starts fn(arg) on a thread. `core` and `prio` place it on the Switch and mean nothing on a
// host. Returns 0, having said why, if there's no such core to have (one outside the
// process's, or the caller's own) or no thread: the caller then does the work itself.
Worker *worker_start(const char *name, int core, int prio, void (*fn)(void *), void *arg);
void worker_join(Worker *worker);  // Waits for fn to return, and frees it. 0 is fine.

// An event: signalled once, it lets one wait through, before or after.
typedef struct WorkerEvent WorkerEvent;
WorkerEvent *worker_event_make(void);
void worker_event_free(WorkerEvent *event);
void worker_event_signal(WorkerEvent *event);
void worker_event_wait(WorkerEvent *event, uint64_t nanoseconds);  // Or until the time's up.

// The reader's sleep. The reader marks itself asleep and then looks once more (`ready`); the
// writer publishes and then looks at the mark. Both orders are sequentially consistent, so
// at least one of them sees the other. The time limit is only a net under that.
typedef struct {
  _Atomic int asleep;
  WorkerEvent *event;
} WorkerWake;
enum { WORKER_SLEEP_NS = 100000000 };

static inline void worker_sleep(WorkerWake *wake, int (*ready)(void *), void *arg) {
  atomic_exchange_explicit(&wake->asleep, 1, memory_order_seq_cst);
  atomic_thread_fence(memory_order_seq_cst);
  if (!ready(arg)) worker_event_wait(wake->event, WORKER_SLEEP_NS);
  atomic_store_explicit(&wake->asleep, 0, memory_order_seq_cst);
}

// After publishing. One signal a sleep: the first caller takes the mark.
static inline void worker_wake(WorkerWake *wake) {
  atomic_thread_fence(memory_order_seq_cst);
  if (atomic_load_explicit(&wake->asleep, memory_order_relaxed) && atomic_exchange_explicit(&wake->asleep, 0, memory_order_seq_cst))
    worker_event_signal(wake->event);
}

// A queue of `size` (a power of two) items in the caller's array: one thread puts, one takes.
// The indices only grow, and wrap; an item belongs to the reader from the tail's store to the
// head's.
typedef struct {
  _Atomic uint32_t head, tail;  // Taken and put so far.
  uint32_t size;
} WorkerQueue;

static inline int worker_queue_empty(WorkerQueue *queue) {
  return atomic_load_explicit(&queue->head, memory_order_relaxed) == atomic_load_explicit(&queue->tail, memory_order_acquire);
}
// The writer's next free slot, or -1 when it's full; filled, it is handed over by _put.
static inline int worker_queue_room(WorkerQueue *queue) {
  uint32_t tail = atomic_load_explicit(&queue->tail, memory_order_relaxed);
  if (tail - atomic_load_explicit(&queue->head, memory_order_acquire) == queue->size) return -1;
  return (int)(tail & (queue->size - 1));
}
static inline void worker_queue_put(WorkerQueue *queue) {
  atomic_store_explicit(&queue->tail, atomic_load_explicit(&queue->tail, memory_order_relaxed) + 1, memory_order_release);
}
// The reader's next item, or -1 when there's none; read, its slot is given back by _took.
static inline int worker_queue_next(WorkerQueue *queue) {
  uint32_t head = atomic_load_explicit(&queue->head, memory_order_relaxed);
  if (head == atomic_load_explicit(&queue->tail, memory_order_acquire)) return -1;
  return (int)(head & (queue->size - 1));
}
static inline void worker_queue_took(WorkerQueue *queue) {
  atomic_store_explicit(&queue->head, atomic_load_explicit(&queue->head, memory_order_relaxed) + 1, memory_order_release);
}
