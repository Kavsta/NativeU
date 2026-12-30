// SPDX-License-Identifier: MPL-2.0
// Switch: Horizon has no mmap. The guest window is made in src/nx_guest_memory.c; the only
// other user, memory_watch.c (debug watchpoints), gets a refusal and says so.
#pragma once
#include <stddef.h>
#include <sys/types.h>
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_FIXED 0x10
#define MAP_ANONYMOUS 0x20
#define MAP_FAILED ((void *)-1)
static inline int mprotect(void *address, size_t bytes, int protection) { (void)address; (void)bytes; (void)protection; return -1; }
