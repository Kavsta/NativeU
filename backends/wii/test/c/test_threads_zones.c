// threads.c's interrupt zone (kirbyengine1 step 0): with WII_RECOMP_GX_ZONES on, an interrupt handler's
// time on the game's thread is ZONE_GAME_IRQ, from enter_exception to the handler's context load, and the
// interrupted code goes on in the zone it was in. Off, nothing is timed.
#define _DARWIN_C_SOURCE
#include <string.h>
#include <time.h>
#include "../harness.h"
#include "gx_zones.h"

uint32_t hw_read(uint32_t a, int n) { return 0; }
void hw_write(uint32_t a, uint32_t v, int n) {}
void interrupts_turned_on_soon(void) {}
void ps_load(uint32_t address, int w, int gqr, int rd) {}
void ps_store(uint32_t address, int w, int gqr, int rs) {}
void load_context(void);

static const uint32_t CONTEXT = 0x80003000u;
static int handled;

static void sleep_ms(int ms) {
  struct timespec pause = {0, (long)ms * 1000000L};
  nanosleep(&pause, 0);
}

// The handler: some work, then the SDK's OSLoadContext of the interrupted context (as the dispatcher does).
void dispatch(uint32_t address) {
  CHECK_EQ(address, 0x80000500u);
  handled++;
  sleep_ms(30);
  cpu.r[3] = CONTEXT;
  load_context();
  CHECK(0);  // load_context doesn't come back.
}

static double zone_ms(int zone) { return (double)gx_zone_ticks[zone] * 1000.0 / gx_zone_tick_hz(); }

int main(int count, char **arguments) {
  memory_start();
  wr32(0x800000d4, CONTEXT);
  cpu.r[1] = 0x80400000u;
  int on = count > 1 && !strcmp(arguments[1], "on");
  if (on) setenv("WII_RECOMP_GX_ZONES", "1", 1);
  gx_zones_thread(ZONE_GAME);
  int left = gx_zone_enter(ZONE_GAME_AUDIO);
  sleep_ms(2);
  enter_exception(4, 0x80000500u);
  CHECK_EQ(handled, 1);
  if (on) {
    CHECK_EQ(gx_zone_current, ZONE_GAME_AUDIO);  // Back in the zone the interrupt came in.
    CHECK(zone_ms(ZONE_GAME_IRQ) >= 29.5 && zone_ms(ZONE_GAME_IRQ) < 300);
    double audio = zone_ms(ZONE_GAME_AUDIO);
    CHECK(audio >= 1.5 && audio < 25);  // Not the handler's 30 ms (sleeps run long on a loaded machine).
    sleep_ms(2);
    gx_zone_leave(left);
    CHECK_EQ(gx_zone_current, ZONE_GAME);
    CHECK(zone_ms(ZONE_GAME_AUDIO) >= audio + 1.5);
  } else {
    for (int zone = 0; zone < ZONE_COUNT; zone++) CHECK(gx_zone_ticks[zone] == 0);
  }
  printf(failures ? "" : "ok\n");
  return failures != 0;
}
