// The processor-time log (cpu_log.c): the per-frame arithmetic, a thread's own time
// growing while it works, and nothing read while the log is off.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu_log.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAILED line %d: %s\n", __LINE__, #cond); failures++; } } while (0)

static volatile double sink;

int main(int count, char **arguments) {
  (void)count;
  if (!strcmp(arguments[1], "off")) {
    CHECK(!cpu_log_wanted());
    cpu_log_thread(CPU_LOG_GAME);
    cpu_log_second(60);  // Prints nothing while off.
    printf(failures ? "" : "ok\n");
    return failures != 0;
  }
  CHECK(cpu_log_wanted());
  CHECK(cpu_log_ms_per_frame(1.0, 1.6, 60) > 9.999 && cpu_log_ms_per_frame(1.0, 1.6, 60) < 10.001);
  CHECK(cpu_log_ms_per_frame(-1, 1.0, 60) == -1);   // No earlier reading.
  CHECK(cpu_log_ms_per_frame(2.0, 1.0, 60) == -1);  // A clock that went back.
  CHECK(cpu_log_ms_per_frame(1.0, 2.0, 0) == -1);   // No frames shown.
  cpu_log_thread(CPU_LOG_GAME);
  cpu_log_thread(7);  // Not a role: ignored.
  cpu_log_second(30);  // The first reading only sets the start.
  double x = 0;
  for (long i = 0; i < 60000000; i++) x += (double)i * 1e-9;
  sink = x;
  cpu_log_second(30);
  printf(failures ? "" : "ok\n");
  return failures != 0;
}
