// The disc drive's contents. A disc is either a recompiled disc image (recomp/tools/
// make_disc.py), which carries its own native code, or an extracted disc's system
// folder, used while developing. Programs reach it through /dev/di (dvd.c); the console
// reads it directly to boot a disc.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "disc_pack.h"

// Puts a disc in the drive: an image file, or a folder holding boot.bin, fst.bin and
// main.dol beside a files folder. A folder whose boot.bin has no game ID, as a system
// title's has, leaves the drive empty. Returns 0, leaving it empty, if it can't be read.
// A disc pack's index (disc_pack.h, recomp/tools/pack_disc.py) is read like the folder it
// was packed from.
int drive_insert(const char *path);
// Whether the disc in the drive is read from a disc pack.
int drive_is_pack(void);
// The pack's counters (disc_pack_stats), or 0 when the disc isn't read from a pack.
int drive_pack_stats(DiscPackStats *stats);
void drive_eject(void);
int drive_has_disc(void);
// Whether the disc in the drive is a GameCube disc (its ID's mark at 0x1c), which the
// console plays in GameCube mode. Its "data partition" is then the whole disc.
int drive_is_gamecube(void);

// Reads the data partition, at its own offsets. Returns 0 if any of it can't be read.
int drive_read(uint64_t offset, uint32_t bytes, uint8_t *out);

// Reads the disc's unencrypted area: its header, partition table and region. Like a real
// drive, only the start of the disc can be read this way. Returns 0 outside it.
int drive_read_raw(uint64_t offset, uint32_t bytes, uint8_t *out);

// The disc's ticket and TMD. Returns the bytes read, or 0 if it has none.
size_t drive_ticket(uint8_t *out, size_t limit);
size_t drive_tmd(uint8_t *out, size_t limit);

// Writes the image's native code for this platform to `folder`, under a name that
// changes with its contents, and puts that path in `path`. Returns 0 if the disc has
// none for this platform, or isn't an image.
int drive_native(const char *folder, char *path, size_t limit);

// The shader recipes the image carries (gx_recipes.c), in a buffer the caller frees, or 0.
void *drive_shaders(size_t *bytes);

// This platform's name in an image, such as darwin-x86_64.
const char *drive_platform(void);
// Set by a platform to hear each disc file the game starts reading (its name in the disc folder or pack).
extern void (*drive_file_read_hook)(const char *name);
extern void (*drive_menu_read_hook)(const char *name);  // the settings screen's title hint (settings_menu.h)

// For the I/O worker (io_worker.c), which reads the disc on a thread of its own.
// Called once before it starts: from then on the files are read under a lock.
void drive_share(void);
// The part of drive_read that belongs to the game's thread (the log, the file hook, opening
// watched pages), done when a read is handed over; and the rest of it, for the worker.
void drive_read_started(uint64_t offset, uint32_t bytes, uint8_t *out);
int drive_read_quietly(uint64_t offset, uint32_t bytes, uint8_t *out);
// Where the file holding `offset` starts and (returned) ends; 0 between files.
uint64_t drive_file_end(uint64_t offset, uint64_t *start);
// Called before the disc goes, so nothing is still reading it.
extern void (*drive_eject_hook)(void);

// Reads that finish later (0: none do, and every read is done when it's asked for). dvd.c and
// di.c offer each request to their hook first.
extern int (*dvd_later)(uint32_t command, uint32_t request);
extern int (*di_read_later)(uint64_t offset, uint32_t bytes, uint8_t *out);  // 1 if taken.
extern void (*di_read_settle)(void);  // Waits for the read taken and finishes it.
int dvd_answer(uint32_t command, uint32_t request);  // The request, answered now.
// Whether a request is a read that would go to the drive, and if so what it reads where.
int dvd_is_read(uint32_t command, uint32_t request, uint64_t *offset, uint32_t *bytes, uint8_t **out);
int dvd_read_result(int ok);  // What the request is answered with.
void di_read_done(int ok);
