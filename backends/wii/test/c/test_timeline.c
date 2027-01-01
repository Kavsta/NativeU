// A blocked trace output must not block the next frame, nor allow capture reuse.
#define _DEFAULT_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "timeline.c"

static atomic_int run_producer;
static void *producer(void *unused) {
  (void)unused;
  while (atomic_load(&run_producer)) timeline_mark("concurrent", 'i');
  return 0;
}

int main(void) {
  assert(!mkfifo("blocked.fifo", 0600));
  timeline_request(1, "blocked.fifo");
  timeline_frame_shown();
  uint32_t calls[TIMELINE_CALLS] = {0x80001234, 0x90002345, 0, 0};
  timeline_mark_calls("first", 'B', calls);
  timeline_frame_shown(); // The writer blocks opening the FIFO; this must return.
  assert(!atomic_load(&timeline_on) && atomic_load(&busy));
  for (int i = 0; i < 100; i++) timeline_frame_shown();
  timeline_request(1, "ignored.json");
  FILE *input = fopen("blocked.fifo", "r");
  assert(input);
  char text[4096];
  size_t count = fread(text, 1, sizeof text - 1, input);
  text[count] = 0;
  fclose(input);
  finish_capture();
  assert(strstr(text, "\"name\":\"first\"") && strstr(text, "80001234 90002345"));
  assert(!strstr(text, "concurrent") && access("ignored.json", F_OK));
  unlink("blocked.fifo");
  timeline_request(2, "parallel.json");
  timeline_frame_shown();
  pthread_t threads[3];
  atomic_store(&run_producer, 1);
  for (int i = 0; i < 3; i++) assert(!pthread_create(threads + i, 0, producer, 0));
  for (int i = 0; i < 20000; i++) timeline_mark("foreground", 'i');
  timeline_frame_shown();
  timeline_frame_shown();
  atomic_store(&run_producer, 0);
  for (int i = 0; i < 3; i++) pthread_join(threads[i], 0);
  finish_capture();
  assert(!atomic_load(&busy));
  timeline_request(1, "absent/failed.json");
  timeline_frame_shown();timeline_frame_shown();finish_capture();
  assert(!atomic_load(&busy));
  timeline_request(1, "retry.json");
  timeline_frame_shown();timeline_frame_shown();finish_capture();
  assert(!atomic_load(&busy) && !access("retry.json", F_OK));
  // Shutdown with an armed but unstarted capture must not wait forever.
  timeline_request(100, "unfinished.json");
  finish_capture();
  puts("ok");
  return 0;
}
