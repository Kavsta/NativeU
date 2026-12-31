// Notices pictures stopping (from the game's thread: a game thread stuck itself waiting on
// the commands thread never reaches the check, so that freeze goes unreported): a game that has shown pictures and then shows none for a
// while. The once-a-second check then lists what each thread waits on (debug.c), so a
// player's log of a frozen picture says where it froze. Plain C, no state of its own.
#pragma once

enum { STALL_SECONDS = 10, STALL_REPORTS_AT_MOST = 4 };

typedef struct {
  unsigned last_count;  // The picture count at the last check.
  unsigned quiet;       // Seconds in a row with no new picture.
  unsigned reports;
  int shown_any;
} StallWatch;

// Once a second, with the running count of pictures shown (a count that may also be set
// back to 0 by someone else, which reads as that many new). Returns 1 when the pictures
// have just been gone for STALL_SECONDS, at most STALL_REPORTS_AT_MOST times.
static inline int stall_watch(StallWatch *w, unsigned count) {
  unsigned shown = count >= w->last_count ? count - w->last_count : count;
  w->last_count = count;
  if (shown) {
    w->shown_any = 1;
    w->quiet = 0;
    return 0;
  }
  if (!w->shown_any) return 0;
  if (++w->quiet != STALL_SECONDS || w->reports >= STALL_REPORTS_AT_MOST) return 0;
  w->reports++;
  return 1;
}
