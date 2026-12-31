// Disc reads on a thread of their own (NX_WII_ASYNC_IO=1): io_worker.c.
#pragma once

// On the game's thread, in poll_interrupts before ipc_update: finishes the reads that are done
// (the reply or the drive's interrupt) and starts the ones that waited behind them. Reads are
// only handed to the worker once this has been called, so a build that never calls it reads
// at once, as with the word off.
void io_worker_poll(void);
// On the game's thread: whether a read is out, so an idle wait should be a short one.
int io_worker_busy(void);
// Any thread, before the program's threads must be gone: ends the worker, waiting at most for
// the piece it is reading. A read it leaves is done by the game's thread at its next poll.
void io_worker_stop(void);
// On the game's thread: every request answered before returning (dvd_request's device closing).
void io_worker_settle(void);
// Once a second with WII_RECOMP_FPS_LOG (gx_second_hook: whichever thread presents): a "disc pack:"
// counters line. Only reads counters, from any one thread.
void io_worker_log_second(void);
