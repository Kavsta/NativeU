// The zones (gx_zones.h): their totals, and their line once a second (WII_RECOMP_GX_ZONES=1).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

#include "gx_zones.h"

int gx_zones_on = -1;
_Atomic uint64_t gx_zone_ticks[ZONE_COUNT];
_Thread_local int gx_zone_current = ZONE_NONE;
_Thread_local uint64_t gx_zone_since;

double gx_zone_tick_hz(void) {
#if defined(__SWITCH__)
  return (double)armGetSystemTickFreq();
#else
  return 1e9;
#endif
}

static int zones_wanted(void) {
  if (gx_zones_on < 0) {
    const char *value = getenv("WII_RECOMP_GX_ZONES");
    gx_zones_on = value && *value >= '1' && *value <= '9' ? (*value >= '2' ? 2 : 1) : 0;
  }
  return gx_zones_on;
}

void gx_zones_thread(int base) {
  if (!zones_wanted() || base < 0 || base >= ZONE_COUNT) return;
  gx_zone_since = gx_zone_now();
  gx_zone_current = base;
}

static const char *const zone_names[ZONE_COUNT] = {
    "game", "ring-full", "handed", "idle", "audio", "pipe", "disc", "irq", "parse", "draw", "vertex", "tev", "xf", "shader",
    "texture", "state", "backend", "copy", "present", "clear", "fence", "acquire", "handed", "held", "yield", "idle", "run", "wait"};

int gx_zones_format(const double *ms, char *out, int size) {
  int at = snprintf(out, (size_t)size, "zones");
  for (int zone = 0; zone < ZONE_COUNT && at < size; zone++) {
    at += snprintf(out + at, (size_t)(size - at), "%s %s %.3f", zone == ZONE_GX_PARSE ? " | gx" : zone == ZONE_MIX_RUN ? " | mix" : "", zone_names[zone], ms[zone]);
  }
  return at < size ? at : size - 1;
}

void gx_zones_second(unsigned frames) {
  if (zones_wanted() <= 0 || !frames) return;
  static uint64_t before[ZONE_COUNT];
  double ms[ZONE_COUNT], scale = 1000.0 / gx_zone_tick_hz() / frames;
  for (int zone = 0; zone < ZONE_COUNT; zone++) {
    uint64_t now = atomic_load_explicit(&gx_zone_ticks[zone], memory_order_relaxed);
    ms[zone] = (double)(now - before[zone]) * scale;
    before[zone] = now;
  }
  char line[640];
  gx_zones_format(ms, line, sizeof line);
  fprintf(stderr, "%s\n", line);
}
