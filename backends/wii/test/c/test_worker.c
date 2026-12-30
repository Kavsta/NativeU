// worker.h: the queue's order through full, empty and the indices' wrap, and a reader that sleeps.
#include <stdio.h>
#include <string.h>
#include "worker.h"

static int failures;
#define CHECK(test) do { if (!(test)) { printf("FAILED line %d: %s\n", __LINE__, #test); failures++; } } while (0)

enum { SIZE = 8, ITEMS = 200000 };
typedef struct { uint32_t number, twice; } Item;
static Item items[SIZE];
static WorkerQueue queue = {.size = SIZE};
static WorkerWake reader_wake, writer_wake;
static uint32_t taken, wrong;

static int any_item(void *unused) { (void)unused; return !worker_queue_empty(&queue); }
static int any_room(void *unused) { (void)unused; return worker_queue_room(&queue) >= 0; }

static void read_all(void *unused) {
  (void)unused;
  while (taken < ITEMS) {
    int at = worker_queue_next(&queue);
    if (at < 0) { worker_sleep(&reader_wake, any_item, 0); continue; }
    if (items[at].number != taken || items[at].twice != taken * 2) wrong++;
    memset(&items[at], 0xff, sizeof items[at]);
    worker_queue_took(&queue);
    worker_wake(&writer_wake);
    taken++;
  }
}

static void nothing(void *flag) { *(int *)flag = 1; }

int main(void) {
  // One thread: full, empty, and over the wrap of the indices.
  WorkerQueue small = {.size = 2};
  atomic_store(&small.head, UINT32_MAX), atomic_store(&small.tail, UINT32_MAX);
  CHECK(worker_queue_empty(&small) && worker_queue_next(&small) == -1);
  CHECK(worker_queue_room(&small) == 1);
  worker_queue_put(&small);
  CHECK(worker_queue_room(&small) == 0);
  worker_queue_put(&small);
  CHECK(worker_queue_room(&small) == -1);
  CHECK(worker_queue_next(&small) == 1);
  worker_queue_took(&small);
  CHECK(worker_queue_next(&small) == 0 && worker_queue_room(&small) == 1);
  worker_queue_took(&small);
  CHECK(worker_queue_empty(&small));

  WorkerEvent *event = worker_event_make();  // A signal before the wait still ends it; it ends one.
  worker_event_signal(event);
  worker_event_wait(event, 60000000000ull);
  worker_event_wait(event, 1000);
  worker_event_free(event);

  int ran = 0;
  worker_join(worker_start("nothing", 0, WORKER_PRIO_LOW, nothing, &ran));
  CHECK(ran);

  atomic_store(&queue.head, UINT32_MAX - 1000), atomic_store(&queue.tail, UINT32_MAX - 1000);
  reader_wake.event = worker_event_make(), writer_wake.event = worker_event_make();
  Worker *reader = worker_start("reader", 0, WORKER_PRIO_LOW, read_all, 0);
  for (uint32_t i = 0; i < ITEMS;) {
    int at = worker_queue_room(&queue);
    if (at < 0) { worker_sleep(&writer_wake, any_room, 0); continue; }
    items[at] = (Item){i, i * 2};
    worker_queue_put(&queue);
    worker_wake(&reader_wake);
    i++;
  }
  worker_join(reader);
  CHECK(!wrong);
  if (!failures) printf("ok\n");
  return failures != 0;
}
