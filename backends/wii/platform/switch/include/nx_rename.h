// SPDX-License-Identifier: MPL-2.0
// Switch (forced on the runtime with -include): rename() replacing an existing file as POSIX and Windows do.
// Horizon's FAT refuses a rename onto an existing name (EEXIST), so every save written as
// "temporary, then rename over the old one" (files.c, profile.c, fs.c) failed after the first.
#pragma once
#include <stdio.h>

int nx_wii_rename(const char *from, const char *to);
#define rename(from, to) nx_wii_rename(from, to)

// A save cut between the two steps of a replacing rename is put back before it is looked for (files.c).
int nx_wii_rename_recover(const char *path);
#define NX_WII_RENAME_RECOVER 1
