// Texture decoding shared with a worker (NX_WII_TEX_WORKER=1): tex_worker.c.
#pragma once

// Any thread, before the program's threads must be gone: ends the worker once the run it is on
// is done. The graphics thread then decodes alone.
void tex_worker_stop(void);
