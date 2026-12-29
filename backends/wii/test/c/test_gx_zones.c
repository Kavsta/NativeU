// The zones (gx_zones.h, gx_zones.c): lap timing puts each stretch of a thread's
// wall time in the zone it was in, nested zones give the time back to the outer one, a
// thread with no base zone times nothing, and nothing is timed or printed while off.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gx_zones.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAILED line %d: %s\n", __LINE__, #cond); failures++; } } while (0)

static void sleep_ms(int ms) {
  struct timespec pause = {0, (long)ms * 1000000L};
  nanosleep(&pause, 0);
}

static double zone_ms(int zone) { return (double)gx_zone_ticks[zone] * 1000.0 / gx_zone_tick_hz(); }

static void *unbased(void *unused) {
  (void)unused;
  int left = gx_zone_enter(ZONE_GX_BACKEND);  // No base: nothing timed.
  CHECK(left == ZONE_NONE);
  sleep_ms(5);
  gx_zone_leave(left);
  return 0;
}

int main(int count, char **arguments) {
  (void)count;
  if (!strcmp(arguments[1], "off")) {
    gx_zones_thread(ZONE_GAME);
    int left = gx_zone_enter(ZONE_GX_VERTEX);
    CHECK(left == ZONE_NONE);
    sleep_ms(2);
    gx_zone_leave(left);
    for (int zone = 0; zone < ZONE_COUNT; zone++) CHECK(gx_zone_ticks[zone] == 0);
    gx_zones_second(60);  // Prints nothing while off.
    printf(failures ? "" : "ok\n");
    return failures != 0;
  }
  if (!strcmp(arguments[1], "format")) {
    double ms[ZONE_COUNT];
    for (int zone = 0; zone < ZONE_COUNT; zone++) ms[zone] = zone + 0.5;
    char line[640];
    int length = gx_zones_format(ms, line, sizeof line);
    CHECK(length == (int)strlen(line));
    CHECK(!strcmp(line, "zones game 0.500 ring-full 1.500 handed 2.500 idle 3.500 audio 4.500 pipe 5.500 disc 6.500 irq 7.500"
                        " | gx parse 8.500 draw 9.500 vertex 10.500 tev 11.500"
                        " xf 12.500 shader 13.500 texture 14.500 state 15.500 backend 16.500 copy 17.500 present 18.500 clear 19.500"
                        " fence 20.500 acquire 21.500 handed 22.500 held 23.500 yield 24.500 idle 25.500 | mix run 26.500 wait 27.500"));
    char small[16];
    CHECK(gx_zones_format(ms, small, sizeof small) == 15);  // Cut, never past the end.
    printf(failures ? "" : "ok\n");
    return failures != 0;
  }
  // On: a game thread's 40 ms: 10 in game code, 20 in vertices with 5 of them in the backend
  // nested inside, 10 back in game code.
  uint64_t start = gx_zone_now();
  gx_zones_thread(ZONE_GAME);
  sleep_ms(10);
  int outer = gx_zone_enter(ZONE_GX_VERTEX);
  CHECK(outer == ZONE_GAME);
  sleep_ms(10);
  int inner = gx_zone_enter(ZONE_GX_BACKEND);
  CHECK(inner == ZONE_GX_VERTEX);
  sleep_ms(5);
  gx_zone_leave(inner);
  sleep_ms(5);
  gx_zone_leave(outer);
  sleep_ms(10);
  gx_zone_enter(ZONE_GAME);  // Closes the open stretch.
  double wall = (double)(gx_zone_now() - start) * 1000.0 / gx_zone_tick_hz();
  double sum = 0;
  for (int zone = 0; zone < ZONE_COUNT; zone++) sum += zone_ms(zone);
  CHECK(sum <= wall + 0.01 && sum > wall - 1.0);  // The zones are the thread's wall time.
  CHECK(zone_ms(ZONE_GAME) >= 19.5 && zone_ms(ZONE_GAME) < 35);
  CHECK(zone_ms(ZONE_GX_VERTEX) >= 9.5 && zone_ms(ZONE_GX_VERTEX) < 25);   // 15 of its own, not 20.
  CHECK(zone_ms(ZONE_GX_BACKEND) >= 4.5 && zone_ms(ZONE_GX_BACKEND) < 15);
  CHECK(zone_ms(ZONE_GX_PARSE) == 0);
  pthread_t thread;
  pthread_create(&thread, 0, unbased, 0);
  pthread_join(thread, 0);
  CHECK(zone_ms(ZONE_GX_BACKEND) < 15);
  gx_zones_second(10);  // The line: ms a frame over 10 frames.
  gx_zones_second(10);  // Nothing since: all zero (the totals are deltas).
  printf(failures ? "" : "ok\n");
  return failures != 0;
}
