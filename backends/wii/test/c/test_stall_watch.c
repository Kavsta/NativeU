// stall_watch.h: a picture count checked once a second.
#include "../../recomp/runtime/stall_watch.h"
#include "../harness.h"
int main(void) {
  StallWatch w = {0};
  // Before the first picture (booting, a long first load), quiet is never reported.
  for (int i = 0; i < 30; i++) CHECK_EQ(stall_watch(&w, 0), 0);
  CHECK_EQ(stall_watch(&w, 60), 0);
  CHECK_EQ(stall_watch(&w, 120), 0);
  // Pictures stop: reported once, at exactly STALL_SECONDS.
  for (int i = 1; i < STALL_SECONDS; i++) CHECK_EQ(stall_watch(&w, 120), 0);
  CHECK_EQ(stall_watch(&w, 120), 1);
  for (int i = 0; i < 20; i++) CHECK_EQ(stall_watch(&w, 120), 0);
  // A count set back to 0 and grown again reads as new pictures, not as quiet.
  CHECK_EQ(stall_watch(&w, 30), 0);
  CHECK_EQ(w.quiet, 0);
  // One picture in the quiet seconds starts the count again.
  for (int i = 1; i < STALL_SECONDS; i++) CHECK_EQ(stall_watch(&w, 30), 0);
  CHECK_EQ(stall_watch(&w, 31), 0);
  for (int i = 1; i < STALL_SECONDS; i++) CHECK_EQ(stall_watch(&w, 31), 0);
  CHECK_EQ(stall_watch(&w, 31), 1);
  // At most STALL_REPORTS_AT_MOST reports in a run.
  unsigned count = 31;
  while (w.reports < STALL_REPORTS_AT_MOST) {
    CHECK_EQ(stall_watch(&w, ++count), 0);  // Pictures come back, then stop again.
    for (int i = 1; i < STALL_SECONDS; i++) CHECK_EQ(stall_watch(&w, count), 0);
    CHECK_EQ(stall_watch(&w, count), 1);
  }
  CHECK_EQ(stall_watch(&w, ++count), 0);
  for (int i = 0; i < 3 * STALL_SECONDS; i++) CHECK_EQ(stall_watch(&w, count), 0);
  CHECK_EQ(w.reports, STALL_REPORTS_AT_MOST);
  // A count reset to 0 while quiet stays quiet (0 new).
  StallWatch v = {0};
  CHECK_EQ(stall_watch(&v, 5), 0);
  CHECK_EQ(stall_watch(&v, 0), 0);
  CHECK_EQ(v.quiet, 1);
  return finish();
}
